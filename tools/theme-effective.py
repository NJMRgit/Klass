#!/usr/bin/env python3
"""Merge Klass appearance defaults and a mode's Advanced overrides into kwinrc.

Appearance (Glass and Outlines) is stored in klass-theme-defaults. A mode that
enables Advanced keeps only the settings it changed from those defaults in
klass-theme-overrides.json. This helper writes the merged values into kwinrc's
[Effect-blurplus] and [Round-Corners] groups before the theme script writes the
mode's own tint/outline/shadow colours.

It also exposes a small batch config writer (used by klass and
klass-theme-auto) so a theme switch updates kwinrc in one atomic write instead
of spawning one kwriteconfig6 process per key. The writer preserves unrelated
lines and permissions, keeps KConfig escaping, retries on a concurrent edit and
emits KConfigWatcher's normal change notification when requested.

Marker for older/newer helpers: KLASS_EFFECTIVE_BATCH_V1
"""
import json
import math
import os
import re
import shutil
import stat
import subprocess
import sys
from pathlib import Path

GROUPS = ("Effect-blurplus", "Round-Corners")

# KConfig identifiers are written directly into kwinrc section headers and
# ``key=value`` lines.  Restrict them strictly so an override file (or a
# ``--set`` argument) can never inject a new section or entry via newlines,
# brackets, equals signs or whitespace.
KCONFIG_NAME_RE = re.compile(r"^[A-Za-z0-9_][A-Za-z0-9_.-]{0,127}$")


def validate_kconfig_name(value, kind="key"):
    if not isinstance(value, str) or not KCONFIG_NAME_RE.fullmatch(value):
        raise ValueError("invalid KConfig %s name: %r" % (kind, value))
    return value


def validate_kconfig_group(group):
    return validate_kconfig_name(group, "group")


def validate_kconfig_key(key):
    return validate_kconfig_name(key, "key")


def _finite_number(value):
    return (isinstance(value, (int, float)) and not isinstance(value, bool)
            and math.isfinite(value))


def _reject_json_constant(token):
    raise ValueError("non-finite JSON value: %s" % token)

# The selected mode's tint, outline and shadow colours belong to the theme
# script, which writes them itself right after this merge. Do not copy the
# Appearance defaults' copies of these keys into kwinrc first: the defaults may
# hold another mode's colours, and reloading effects in between visibly flashes
# that other theme before the chosen one is applied.
MODE_COLOR_KEYS = {
    "Effect-blurplus": {"TintColor"},
    "Round-Corners": {
        "ShadowColor",
        "InactiveShadowColor",
        "OutlineColor",
        "InactiveOutlineColor",
        "SecondOutlineColor",
        "InactiveSecondOutlineColor",
    },
}


def config_home():
    return Path(os.environ.get("XDG_CONFIG_HOME") or (Path.home() / ".config"))


def schedule_paths():
    state_home = Path(os.environ.get("XDG_STATE_HOME") or (Path.home() / ".local" / "state"))
    return (state_home / "klass" / "schedule", Path.home() / ".klass-schedule")


def read_scheduled_mode():
    for path in schedule_paths():
        try:
            text = path.read_text(encoding="utf-8")
        except OSError:
            continue
        for line in text.splitlines():
            if line.startswith("_MODE="):
                return line.split("=", 1)[1].strip().strip('"')
    return ""


def decode_kconfig(value):
    out = []
    i = 0
    n = len(value)
    while i < n:
        if value[i] == "\\" and i + 1 < n:
            nxt = value[i + 1]
            if nxt == "x" and i + 3 < n:
                try:
                    out.append(chr(int(value[i + 2:i + 4], 16)))
                    i += 4
                    continue
                except ValueError:
                    pass
            mapping = {"n": "\n", "t": "\t", "r": "\r", "\\": "\\", "s": " ", ",": ","}
            out.append(mapping.get(nxt, nxt))
            i += 2
        else:
            out.append(value[i])
            i += 1
    return "".join(out)


def escape_kconfig(value):
    """Encode a string the way KConfig's writeEntry(QString) does."""
    text = str(value)
    if not text:
        return ""
    out = []
    last = len(text) - 1
    for i, ch in enumerate(text):
        code = ord(ch)
        if ch == "\\":
            out.append("\\\\")
        elif ch == "\n":
            out.append("\\n")
        elif ch == "\r":
            out.append("\\r")
        elif ch == "\t":
            out.append("\\t")
        elif ch == " " and (i == 0 or i == last):
            out.append("\\s")
        elif code < 0x20 or code == 0x7F:
            out.append("\\x%02x" % code)
        else:
            out.append(ch)
    return "".join(out)


def parse_kconfig(path, wanted_groups):
    groups = {name: {} for name in wanted_groups}
    try:
        text = Path(path).read_text(encoding="utf-8", errors="surrogateescape")
    except OSError:
        return groups
    current = None
    for raw in text.splitlines():
        line = raw.strip()
        if not line or line.startswith("#") or line.startswith(";"):
            continue
        if line.startswith("[") and line.endswith("]"):
            name = line[1:-1]
            current = groups.get(name)
            continue
        if current is None or "=" not in raw:
            continue
        key, value = raw.split("=", 1)
        current[key.strip()] = decode_kconfig(value)
    return groups


def format_value(value):
    if isinstance(value, bool):
        return "true" if value else "false"
    if isinstance(value, (int, float)):
        if not _finite_number(value):
            raise ValueError("non-finite numeric value: %r" % (value,))
        if isinstance(value, float) and value.is_integer():
            return str(int(value))
        return str(value)
    if isinstance(value, str):
        return value
    raise ValueError("unsupported override value type: %s" % type(value).__name__)


def desired_groups(mode):
    home = config_home()
    defaults_path = home / "klass-theme-defaults"
    kwin_path = home / "kwinrc"
    current = parse_kconfig(kwin_path, GROUPS)
    if defaults_path.exists():
        defaults = parse_kconfig(defaults_path, GROUPS)
    else:
        defaults = current
    merged = {group: dict(defaults.get(group, {})) for group in GROUPS}
    if mode:
        try:
            data = json.loads(
                (home / "klass-theme-overrides.json").read_text(encoding="utf-8"),
                parse_constant=_reject_json_constant,
            )
        except Exception:
            data = {}
        entry = data.get(mode.upper()) if isinstance(data, dict) else None
        if isinstance(entry, dict) and entry.get("advanced") is True:
            for group in GROUPS:
                overrides = entry.get(group)
                if not isinstance(overrides, dict):
                    continue
                for key, value in overrides.items():
                    try:
                        validate_kconfig_key(key)
                        formatted = format_value(value)
                    except ValueError:
                        # Ignore malformed/untrusted override entries instead of
                        # ever letting them reach kwinrc.
                        continue
                    merged[group][key] = formatted
    for group in GROUPS:
        for key in MODE_COLOR_KEYS.get(group, ()):
            merged[group].pop(key, None)
    # Plasma's own frames are rounded by the style SVG; Glass rounds its blurred
    # backdrop with its window corner radius.  Keep both radii equal so the blur
    # corners stay inside the SVG corners.  (If UseDeclaredCornerRadius is on,
    # the window's declared radius wins instead.)
    radius = merged.get("Round-Corners", {}).get("Size")
    declared = str(merged.get("Effect-blurplus", {}).get("UseDeclaredCornerRadius", "false")).lower()
    if radius is not None and declared not in ("true", "1", "yes", "on"):
        merged.setdefault("Effect-blurplus", {})["TopCornerRadius"] = radius
        merged["Effect-blurplus"]["BottomCornerRadius"] = radius
    return merged, current


def _line_ending(line):
    if line.endswith("\r\n"):
        return "\r\n"
    if line.endswith("\n"):
        return "\n"
    return "\n"


def _section_spans(lines):
    """Return [(name, header_index, end_index)] for each section in lines."""
    headers = []
    for idx, raw in enumerate(lines):
        stripped = raw.strip()
        if stripped.startswith("[") and stripped.endswith("]"):
            headers.append((idx, stripped[1:-1]))
    spans = []
    for pos, (idx, name) in enumerate(headers):
        end = headers[pos + 1][0] if pos + 1 < len(headers) else len(lines)
        spans.append((name, idx, end))
    return spans


def _entry_key(raw):
    stripped = raw.strip()
    if not stripped or stripped.startswith("#") or stripped.startswith(";") or stripped.startswith("["):
        return None
    if "=" not in raw:
        return None
    return raw.split("=", 1)[0].strip()


def _apply_operation(lines, group, key, value):
    """Apply one KConfig entry edit to lines in-place. Return True if changed."""
    validate_kconfig_group(group)
    validate_kconfig_key(key)
    if value is not None:
        if not isinstance(value, str):
            value = format_value(value)
        if not isinstance(value, str):
            value = str(value)
    spans = _section_spans(lines)
    target_spans = [(h, e) for name, h, e in spans if name == group]
    if value is None:
        remove = []
        for h, e in target_spans:
            for idx in range(h + 1, e):
                if _entry_key(lines[idx]) == key:
                    remove.append(idx)
        if not remove:
            return False
        for idx in reversed(remove):
            del lines[idx]
        return True

    new_line = "%s=%s" % (key, escape_kconfig(value))
    found = False
    changed = False
    for h, e in target_spans:
        for idx in range(h + 1, e):
            if _entry_key(lines[idx]) != key:
                continue
            found = True
            raw = lines[idx]
            ending = _line_ending(raw)
            raw_value = raw.rstrip("\r\n").split("=", 1)[1]
            if decode_kconfig(raw_value) == str(value):
                continue
            lines[idx] = new_line + ending
            changed = True
    if found:
        return changed

    if not target_spans:
        if lines:
            if not lines[-1].endswith("\n"):
                lines[-1] += "\n"
            if lines[-1].strip():
                lines.append("\n")
        lines.append("[%s]\n" % group)
        lines.append(new_line + "\n")
        return True

    header, end = target_spans[-1]
    insert_at = header + 1
    for idx in range(end - 1, header, -1):
        if _entry_key(lines[idx]) is not None:
            insert_at = idx + 1
            break
    if header < len(lines) and not lines[header].endswith("\n"):
        lines[header] += "\n"
    if insert_at > 0 and not lines[insert_at - 1].endswith("\n"):
        lines[insert_at - 1] += "\n"
    lines.insert(insert_at, new_line + "\n")
    return True


def _file_snapshot(path):
    try:
        st = os.stat(path)
    except FileNotFoundError:
        return None
    return (st.st_dev, st.st_ino, st.st_size, st.st_mtime_ns, st.st_ctime_ns)


def _write_config_atomic(path, operations):
    """Apply (group, key, value|None) operations in one atomic file replace."""
    # Resolve the final symlink target (and any symlinked parents) so a
    # symlinked kwinrc stays a symlink and its target is updated instead.
    target = str(Path(path).resolve(strict=False))
    parent = os.path.dirname(target) or "."
    for _attempt in range(4):
        snapshot = _file_snapshot(target)
        try:
            with open(target, "r", encoding="utf-8", errors="surrogateescape", newline="") as f:
                old_text = f.read()
        except FileNotFoundError:
            old_text = ""
        lines = old_text.splitlines(keepends=True)
        for group, key, value in operations:
            _apply_operation(lines, group, key, None if value is None else str(value))
        new_text = "".join(lines)
        if new_text == old_text:
            return True, False
        try:
            os.makedirs(parent, exist_ok=True)
        except OSError:
            raise
        if _file_snapshot(target) != snapshot:
            continue
        fd = None
        tmp_path = None
        try:
            base_name = "." + os.path.basename(target) + "." + str(os.getpid()) + "."
            for _ in range(10):
                candidate = os.path.join(parent, base_name + os.urandom(4).hex() + ".tmp")
                try:
                    fd = os.open(candidate, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
                    tmp_path = candidate
                    break
                except FileExistsError:
                    continue
            if fd is None:
                raise OSError("could not create temporary config file")
            if snapshot is not None:
                st = os.stat(target)
                os.fchmod(fd, stat.S_IMODE(st.st_mode))
                try:
                    os.fchown(fd, st.st_uid, st.st_gid)
                except OSError:
                    pass
            else:
                os.fchmod(fd, 0o600)
            with os.fdopen(fd, "wb") as f:
                fd = None
                f.write(new_text.encode("utf-8", "surrogateescape"))
                f.flush()
                os.fsync(f.fileno())
            if _file_snapshot(target) != snapshot:
                os.unlink(tmp_path)
                tmp_path = None
                continue
            os.replace(tmp_path, target)
            tmp_path = None
            return True, True
        finally:
            if fd is not None:
                try:
                    os.close(fd)
                except OSError:
                    pass
            if tmp_path is not None:
                try:
                    os.unlink(tmp_path)
                except OSError:
                    pass
    return False, False


def _has_session_bus():
    if os.environ.get("DBUS_SESSION_BUS_ADDRESS"):
        return True
    runtime = os.environ.get("XDG_RUNTIME_DIR")
    return bool(runtime and os.path.exists(os.path.join(runtime, "bus")))


def _emit_kconfig_notify(config_name, keys_by_group):
    """Send KConfigWatcher's org.kde.kconfig.notify.ConfigChanged signal."""
    if not keys_by_group:
        return True
    gdbus = shutil.which("gdbus")
    if not gdbus:
        return False
    parts = []
    for group, keys in keys_by_group.items():
        encoded = []
        seen = set()
        for key in keys:
            if key in seen:
                continue
            seen.add(key)
            data = key.encode("utf-8", "surrogateescape")
            encoded.append("[" + ", ".join("byte 0x%02x" % b for b in data) + "]")
        gb = group.encode("utf-8", "surrogateescape")
        group_text = "".join("\\u%04x" % b if b < 0x20 else chr(b) for b in gb)
        parts.append("%s: [%s]" % (json.dumps(group_text), ", ".join(encoded)))
    arg = "{" + ", ".join(parts) + "}"
    object_path = "/" + os.path.basename(config_name.rstrip("/"))
    try:
        result = subprocess.run(
            [gdbus, "emit", "--session", "--object-path", object_path,
             "--signal", "org.kde.kconfig.notify.ConfigChanged", arg],
            check=False, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=5)
        return result.returncode == 0
    except Exception:
        return False


def _legacy_write_ops(file_name, operations, notify=False):
    wrote = False
    for group, key, value in operations:
        args = ["kwriteconfig6", "--file", file_name, "--group", group, "--key", key]
        if notify:
            args.append("--notify")
        if value is None:
            args.append("--delete")
        else:
            args.append(str(value))
        try:
            subprocess.run(args, check=False, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            wrote = True
        except Exception:
            pass
    return wrote


def write_config_ops(file_name, operations, notify=False):
    """Apply batch entry edits to file_name (relative to XDG_CONFIG_HOME or absolute).

    operations: iterable of (group, key, value) with value None to delete.
    Falls back to kwriteconfig6 when the atomic writer cannot be used or a
    requested KConfig notification could not be emitted.
    """
    ops = []
    for group, key, value in operations:
        group = validate_kconfig_group(group)
        key = validate_kconfig_key(key)
        if value is None:
            ops.append((group, key, None))
        else:
            if isinstance(value, (list, tuple, dict, set)):
                raise ValueError("unsupported KConfig value type: %s" % type(value).__name__)
            ops.append((group, key, format_value(value) if not isinstance(value, str) else value))
    if not ops:
        return False
    path = Path(file_name)
    if not path.is_absolute():
        path = config_home() / path

    keys_by_group = {}
    if notify:
        for group, key, _value in ops:
            keys_by_group.setdefault(group, []).append(key)

    bus_available = _has_session_bus()
    atomic_ok = False
    atomic_changed = False
    if not notify or not bus_available or shutil.which("gdbus"):
        try:
            atomic_ok, atomic_changed = _write_config_atomic(str(path), ops)
        except OSError:
            atomic_ok = False
    if notify and atomic_ok:
        if not bus_available or _emit_kconfig_notify(file_name, keys_by_group):
            return True
        # The file is already correct; fall back to kwriteconfig6 so watchers
        # still receive the notification they would have got before.
        _legacy_write_ops(file_name, ops, notify=True)
        return True
    if atomic_ok:
        return atomic_changed
    # Either the direct write failed (e.g. permissions) or notify was requested
    # without a usable emitter. Use the legacy per-key command as a
    # compatibility path; it both writes and sends KConfig notifications.
    return _legacy_write_ops(file_name, ops, notify=notify)


def effective_operations(mode):
    merged, current = desired_groups(mode)
    ops = []
    for group in GROUPS:
        for key, value in merged.get(group, {}).items():
            if current.get(group, {}).get(key) == value:
                continue
            ops.append((group, key, value))
    return ops


def apply_effective(mode, extra_sets=None, notify=False):
    mode = _resolve_mode(mode)
    ops = effective_operations(mode)
    if extra_sets:
        for group, key, value in extra_sets:
            ops.append((group, key, value))
    return write_config_ops("kwinrc", ops, notify=notify)


def _resolve_mode(mode):
    mode = str(mode or "")
    if mode in ("auto", "smart"):
        mode = read_scheduled_mode()
    return mode


def main(argv=None):
    args = list(sys.argv[1:] if argv is None else argv)
    mode = ""
    extra_sets = []
    deletes = []
    notify = False
    i = 0
    while i < len(args):
        arg = args[i]
        if arg == "--notify":
            notify = True
            i += 1
        elif arg == "--mode":
            if i + 1 < len(args):
                mode = args[i + 1]
                i += 2
            else:
                i += 1
        elif arg == "--set":
            if i + 3 < len(args):
                extra_sets.append((args[i + 1], args[i + 2], args[i + 3]))
                i += 4
            else:
                i += 1
        elif arg == "--delete":
            if i + 2 < len(args):
                deletes.append((args[i + 1], args[i + 2]))
                i += 3
            else:
                i += 1
        elif i == 0 and not arg.startswith("-"):
            mode = arg
            i += 1
        else:
            i += 1
    mode = _resolve_mode(mode)
    try:
        ops = effective_operations(mode)
        for group, key, value in extra_sets:
            validate_kconfig_group(group)
            validate_kconfig_key(key)
            ops.append((group, key, value))
        for group, key in deletes:
            validate_kconfig_group(group)
            validate_kconfig_key(key)
            ops.append((group, key, None))
        write_config_ops("kwinrc", ops, notify=notify)
    except ValueError as exc:
        print("theme-effective: %s" % exc, file=sys.stderr)
        return 2
    return 0


if __name__ == "__main__":
    sys.exit(main())
