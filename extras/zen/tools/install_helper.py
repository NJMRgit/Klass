#!/usr/bin/env python3
"""Installation helpers for the Klass Zen extension."""
import argparse
import configparser
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
EXT_ID = "klass-zen@local"
HOST_NAME = "zen_klass"
BEGIN_UC = "/* BEGIN KLASS ZEN EXTENSION */"
END_UC = "/* END KLASS ZEN EXTENSION */"
BEGIN_PALETTE = "/* BEGIN KLASS ZEN PALETTE */"
END_PALETTE = "/* END KLASS ZEN PALETTE */"
BEGIN_UJS = "// BEGIN KLASS ZEN EXTENSION"
END_UJS = "// END KLASS ZEN EXTENSION"
BEGIN_ZEN_DEFAULTS = "// BEGIN KLASS ZEN DEFAULTS"
END_ZEN_DEFAULTS = "// END KLASS ZEN DEFAULTS"

# Safe profile preferences: userChrome.css support, Zen transparency and page styling.
USER_JS_PREFS = [
    ("toolkit.legacyUserProfileCustomizations.stylesheets", "true"),
    ("zen.widget.linux.transparency", "true"),
    ("browser.tabs.allow_transparent_browser", "true"),
    ("zen.theme.content-element-separation", "0"),
]

# Security-sensitive preferences that disable extension signature enforcement and
# auto-disabling. Only written when the user explicitly opts in to the legacy
# Zen Internet bridge (which rewrites a signed third-party XPI).
UNSAFE_USER_JS_PREFS = [
    ("xpinstall.signatures.required", "false"),
    ("extensions.autoDisableScopes", "0"),
]

# Legacy, explicit opt-in only: Zen Internet can receive a tiny external-message
# bridge script so Klass Zen can pause its page styling while the built-in Klass
# page engine is active. Rewriting this signed third-party XPI requires disabling
# extension signature enforcement for the profile, so it is never done by a
# default install. The original XPI is kept for unpatching.
THIRD_PARTY_BRIDGES = {
    "{91aa3897-2634-4a8a-9092-279db23a7689}": {
        "name": "Zen Internet",
        "source": "zen-internet-bridge.js",
        "dest": "klass-bridge.js",
    },
}

# Small compatibility fixes for third-party code. Zen Internet's
# getOrCreateStyleEl creates a detached <style> node and ensureLastInHead then
# creates and appends a second empty one, so a single live applyStyles message
# leaves an empty stylesheet. That breaks opaque -> glass restores on tabs that
# were open while Zen Internet was paused.
THIRD_PARTY_PATCHES = {
    "{91aa3897-2634-4a8a-9092-279db23a7689}": {
        "content-script.js": [
            (
                '  function getOrCreateStyleEl() {\n'
                '    let el = document.getElementById(STYLE_ID);\n'
                '    if (!el) {\n'
                '      el = document.createElement("style");\n'
                '      el.id = STYLE_ID;\n'
                '    }\n'
                '    return el;\n'
                '  }',
                '  function getOrCreateStyleEl() {\n'
                '    let el = document.getElementById(STYLE_ID);\n'
                '    if (!el) {\n'
                '      el = document.createElement("style");\n'
                '      el.id = STYLE_ID;\n'
                '      const head = document.head || document.documentElement;\n'
                '      if (head) head.appendChild(el);\n'
                '    }\n'
                '    return el;\n'
                '  }',
            ),
        ],
    },
}


def zen_base():
    return Path(os.environ.get("XDG_CONFIG_HOME") or (Path.home() / ".config")) / "zen"


def candidate_profiles():
    base = zen_base()
    profiles = []
    ini = base / "profiles.ini"
    if ini.exists():
        parser = configparser.ConfigParser(interpolation=None)
        try:
            parser.read(ini, encoding="utf-8")
            for section in parser.sections():
                if not section.lower().startswith("profile"):
                    continue
                raw = parser.get(section, "Path", fallback="").strip()
                if not raw:
                    continue
                relative = parser.get(section, "IsRelative", fallback="1").strip() != "0"
                path = base / raw if relative else Path(raw)
                path = path.expanduser()
                if path not in profiles:
                    profiles.append(path)
        except Exception:
            pass
    if base.exists():
        for prefs in base.glob("*/prefs.js"):
            path = prefs.parent
            if path not in profiles:
                profiles.append(path)
    return [p for p in profiles if (p / "prefs.js").exists()]


def zen_pids():
    pids = set()
    proc = Path("/proc")
    if not proc.exists():
        return pids
    for entry in proc.iterdir():
        if not entry.name.isdigit():
            continue
        try:
            comm = (entry / "comm").read_text().strip()
        except Exception:
            continue
        if comm in ("zen-bin", "zen"):
            pids.add(int(entry.name))
    return pids


def active_profile(profiles):
    pids = zen_pids()
    if not pids:
        return None
    for profile in profiles:
        try:
            target = os.readlink(profile / "lock")
        except OSError:
            continue
        match = re.search(r":\+(\d+)$", target)
        if match and int(match.group(1)) in pids:
            return profile
    return None


def select_profile(explicit=None):
    if explicit:
        path = Path(explicit).expanduser().resolve()
        if not (path / "prefs.js").exists():
            raise SystemExit("not a Zen profile (missing prefs.js): %s" % path)
        return path
    profiles = candidate_profiles()
    if not profiles:
        raise SystemExit("no Zen profile with prefs.js found under %s" % zen_base())
    active = active_profile(profiles)
    if active is not None:
        return active
    for profile in profiles:
        if (profile / "zen-themes.json").exists() or (profile / "chrome" / "zen-themes.css").exists():
            return profile
    return profiles[0]


def extension_entry(profile):
    try:
        data = json.loads((Path(profile) / "extensions.json").read_text(encoding="utf-8"))
    except Exception:
        return None
    if not isinstance(data, dict):
        return None
    for addon in data.get("addons") or []:
        if isinstance(addon, dict) and addon.get("id") == EXT_ID:
            return addon
    return None


def extension_files(profile):
    ext_dir = Path(profile) / "extensions"
    return [ext_dir / (EXT_ID + ".xpi"), ext_dir / EXT_ID]


def master_enabled():
    state_home = Path(os.environ.get("XDG_STATE_HOME") or (Path.home() / ".local" / "state"))
    path = state_home / "klass" / "zen-enabled"
    try:
        raw = path.read_text(encoding="utf-8").strip().lower()
    except OSError:
        return True
    return raw not in ("off", "false", "0", "no", "disabled")


def extension_enabled(profile):
    if not master_enabled():
        return False
    profile = Path(profile)
    files_exist = any(path.exists() for path in extension_files(profile))
    entry = extension_entry(profile)
    if entry is None:
        return files_exist
    if entry.get("pendingUninstall"):
        return False
    # The enable/disable switch in the add-ons manager is the control for the
    # bridge and default restoration, independent of session active state.
    for key in ("userDisabled", "appDisabled", "embedderDisabled", "softDisabled"):
        if entry.get(key):
            return False
    entry_path = entry.get("path")
    if isinstance(entry_path, str) and entry_path:
        return Path(entry_path).exists()
    return files_exist


FIXED_ZIP_DATE_TIME = (1980, 1, 1, 0, 0, 0)


def zip_write_entry(archive, name, data):
    """Write one deterministic ZIP entry (fixed time, mode and order)."""
    info = zipfile.ZipInfo(name, FIXED_ZIP_DATE_TIME)
    info.compress_type = zipfile.ZIP_DEFLATED
    info.create_system = 3
    info.external_attr = 0o644 << 16
    archive.writestr(info, data)


def package_extension(out_path):
    out_path = Path(out_path)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    files = [
        ROOT / "manifest.json",
        ROOT / "background.js",
        ROOT / "content.js",
        ROOT / "options.html",
        ROOT / "options.css",
        ROOT / "options.js",
    ]
    files.extend(sorted((ROOT / "icons").glob("*.png")))
    with zipfile.ZipFile(out_path, "w", zipfile.ZIP_DEFLATED) as archive:
        for path in files:
            zip_write_entry(archive, path.relative_to(ROOT).as_posix(), path.read_bytes())
    return out_path


def _find_block(lines, begin, end):
    """Return (start, stop) line indexes of a managed block, or None.

    A begin marker without a matching end marker is not treated as a block that
    extends to EOF: doing so would silently delete the rest of the user's file.
    Callers handle the unterminated marker line explicitly."""
    for i, line in enumerate(lines):
        if line.strip() == begin:
            for j in range(i + 1, len(lines)):
                if lines[j].strip() == end:
                    return i, j + 1
            return i, -1
    return None


def set_block(path, begin, end, body_lines):
    path.parent.mkdir(parents=True, exist_ok=True)
    lines = []
    if path.exists():
        lines = path.read_text(encoding="utf-8").splitlines()
    block = [begin, *body_lines, end]
    found = _find_block(lines, begin, end)
    if found is None:
        out = list(lines)
        if out and out[-1].strip() != "":
            out.append("")
        out.extend(block)
    else:
        start, stop = found
        if stop == -1:
            # Unterminated block: replace only the marker line and preserve the
            # remaining lines so user content after it is not swallowed.
            out = lines[:start] + block + lines[start + 1:]
        else:
            out = lines[:start] + block + lines[stop:]
    path.write_text("\n".join(out) + "\n", encoding="utf-8")


def remove_block(path, begin, end):
    if not path.exists():
        return False
    lines = path.read_text(encoding="utf-8").splitlines()
    found = _find_block(lines, begin, end)
    if found is None:
        return False
    start, stop = found
    if stop == -1:
        # Unterminated block: drop only the marker line, keep the rest.
        out = lines[:start] + lines[start + 1:]
    else:
        out = lines[:start] + lines[stop:]
    text = "\n".join(out).rstrip("\n")
    path.write_text((text + "\n") if text else "", encoding="utf-8")
    return True


def zen_palette_state_css():
    state_home = Path(os.environ.get("XDG_STATE_HOME") or (Path.home() / ".local" / "state"))
    path = state_home / "klass" / "zen-palette.css"
    try:
        return path.read_text(encoding="utf-8")
    except OSError:
        return ""


def apply_profile(profile, allow_unsigned=False):
    profile = Path(profile)
    chrome_css = profile / "chrome" / "userChrome.css"
    template = (ROOT / "userChrome.css").read_text(encoding="utf-8")
    body = []
    inside = False
    for line in template.splitlines():
        stripped = line.strip()
        if stripped == BEGIN_UC:
            inside = True
            continue
        if stripped == END_UC:
            inside = False
            continue
        if inside:
            body.append(line)
    set_block(chrome_css, BEGIN_UC, END_UC, body)
    palette_css = zen_palette_state_css()
    if palette_css.strip():
        set_block(chrome_css, BEGIN_PALETTE, END_PALETTE, palette_css.rstrip("\n").splitlines())
    else:
        # Removing/emptying the palette must not leave a stale palette block.
        remove_block(chrome_css, BEGIN_PALETTE, END_PALETTE)

    prefs = list(USER_JS_PREFS)
    if allow_unsigned:
        prefs.extend(UNSAFE_USER_JS_PREFS)
    user_js_lines = [
        'user_pref("%s", %s);' % (key, value) for key, value in prefs
    ]
    remove_block(profile / "user.js", BEGIN_ZEN_DEFAULTS, END_ZEN_DEFAULTS)
    set_block(profile / "user.js", BEGIN_UJS, END_UJS, user_js_lines)


def undo_profile(profile, keep_defaults=False):
    profile = Path(profile)
    remove_block(profile / "chrome" / "userChrome.css", BEGIN_UC, END_UC)
    remove_block(profile / "chrome" / "userChrome.css", BEGIN_PALETTE, END_PALETTE)
    remove_block(profile / "user.js", BEGIN_UJS, END_UJS)
    if not keep_defaults:
        remove_block(profile / "user.js", BEGIN_ZEN_DEFAULTS, END_ZEN_DEFAULTS)


def find_built_host():
    """Return the compiled Rust host (if built) so it can replace the Python bridge."""
    candidates = []
    override = os.environ.get("KLASS_ZEN_HOST", "")
    if override:
        candidates.append(Path(override))
    candidates.extend((
        ROOT / "native" / "target" / "release" / "zen_klass_host",
        ROOT / "native" / "zen_klass_host",
    ))
    return next((path for path in candidates if path.is_file()), None)


def register_host():
    host_dir = Path.home() / ".local" / "lib" / "zen-klass"
    host_dir.mkdir(parents=True, exist_ok=True)
    built = find_built_host()
    if built is not None:
        host_path = host_dir / "zen_klass_host"
        staged = host_dir / ".zen_klass_host.tmp"
        shutil.copy2(built, staged)
        staged.chmod(0o755)
        os.replace(staged, host_path)
        old = host_dir / "zen_klass_host.py"
    else:
        host_path = host_dir / "zen_klass_host.py"
        staged = host_dir / ".zen_klass_host.py.tmp"
        shutil.copy2(ROOT / "native" / "zen_klass_host.py", staged)
        staged.chmod(0o755)
        os.replace(staged, host_path)
        old = host_dir / "zen_klass_host"
    try:
        old.unlink()
    except OSError:
        pass

    manifest_dir = Path.home() / ".mozilla" / "native-messaging-hosts"
    manifest_dir.mkdir(parents=True, exist_ok=True)
    manifest = {
        "name": HOST_NAME,
        "description": "Klass Zen theme and transparency bridge",
        "path": str(host_path),
        "type": "stdio",
        "allowed_extensions": [EXT_ID],
    }
    (manifest_dir / (HOST_NAME + ".json")).write_text(
        json.dumps(manifest, indent=2) + "\n", encoding="utf-8"
    )
    return host_path


def unregister_host():
    manifest = Path.home() / ".mozilla" / "native-messaging-hosts" / (HOST_NAME + ".json")
    try:
        manifest.unlink()
    except OSError:
        pass
    for candidate in (
        Path.home() / ".local" / "lib" / "zen-klass" / "zen_klass_host",
        Path.home() / ".local" / "lib" / "zen-klass" / "zen_klass_host.py",
    ):
        try:
            candidate.unlink()
        except OSError:
            pass


def extension_backup_dir():
    data_home = Path(os.environ.get("XDG_DATA_HOME") or (Path.home() / ".local" / "share"))
    return data_home / "klass-zen" / "extension-backups"


def write_zip_atomic(path, entries):
    path.parent.mkdir(parents=True, exist_ok=True)
    fd, tmp_name = tempfile.mkstemp(prefix="." + path.name + ".", suffix=".tmp", dir=str(path.parent))
    os.close(fd)
    tmp = Path(tmp_name)
    try:
        with zipfile.ZipFile(tmp, "w", zipfile.ZIP_DEFLATED) as archive:
            for name in sorted(entries):
                zip_write_entry(archive, name, entries[name])
        os.replace(tmp, path)
    except BaseException:
        try:
            tmp.unlink()
        except OSError:
            pass
        raise


def patch_third_party_extensions(profile):
    profile = Path(profile)
    extensions_dir = profile / "extensions"
    backups = extension_backup_dir()
    results = []
    if not extension_enabled(profile):
        return [(spec["name"], "Klass Zen extension not enabled")
                for spec in THIRD_PARTY_BRIDGES.values()]
    for ext_id, spec in THIRD_PARTY_BRIDGES.items():
        candidates = [extensions_dir / (ext_id + ".xpi")]
        candidates.extend(sorted(extensions_dir.glob(ext_id + "*.xpi")))
        xpi = next((path for path in candidates if path.is_file()), None)
        if xpi is None:
            results.append((spec["name"], "not installed"))
            continue
        try:
            with zipfile.ZipFile(xpi) as archive:
                entries = {
                    info.filename: archive.read(info.filename)
                    for info in archive.infolist()
                    if not info.is_dir()
                }
        except (OSError, zipfile.BadZipFile) as exc:
            results.append((spec["name"], "could not read XPI: %s" % exc))
            continue
        if "manifest.json" not in entries:
            results.append((spec["name"], "manifest missing"))
            continue
        original_entries = dict(entries)
        dest = spec["dest"]
        already_patched = dest in entries
        backups.mkdir(parents=True, exist_ok=True)
        backup = backups / xpi.name
        if not already_patched or not backup.exists():
            if not already_patched:
                shutil.copy2(xpi, backup)
        try:
            for filename, replacements in THIRD_PARTY_PATCHES.get(ext_id, {}).items():
                raw = entries.get(filename)
                if not raw:
                    continue
                try:
                    text = raw.decode("utf-8")
                except UnicodeDecodeError:
                    continue
                updated = text
                for old, new in replacements:
                    if old in updated:
                        updated = updated.replace(old, new, 1)
                if updated != text:
                    entries[filename] = updated.encode("utf-8")
            manifest = json.loads(entries["manifest.json"].decode("utf-8"))
            background = manifest.setdefault("background", {})
            scripts = list(background.get("scripts") or [])
            if dest not in scripts:
                scripts.append(dest)
            background["scripts"] = scripts
            entries["manifest.json"] = (
                json.dumps(manifest, indent=2) + "\n"
            ).encode("utf-8")
            source = ROOT / "tools" / "bridges" / spec["source"]
            entries[dest] = source.read_bytes()
            note = ""
            # Modified XPIs are unsigned; stale signature files would be invalid.
            for name in list(entries):
                if name == "META-INF" or name.startswith("META-INF/"):
                    del entries[name]
            if entries == original_entries:
                results.append((spec["name"], "already patched"))
                continue
            write_zip_atomic(xpi, entries)
            results.append(
                (spec["name"], ("patched" if not already_patched else "updated") + note)
            )
        except Exception as exc:
            results.append((spec["name"], "patch failed: %s" % exc))
    return results


def unpatch_third_party_extensions(profile):
    profile = Path(profile)
    extensions_dir = profile / "extensions"
    backups = extension_backup_dir()
    results = []
    for ext_id, spec in THIRD_PARTY_BRIDGES.items():
        candidates = [extensions_dir / (ext_id + ".xpi")]
        candidates.extend(sorted(extensions_dir.glob(ext_id + "*.xpi")))
        xpi = next((path for path in candidates if path.is_file()), None)
        if xpi is None:
            continue
        backup = backups / xpi.name
        if not backup.exists():
            results.append((spec["name"], "no backup"))
            continue
        staged = xpi.with_name(xpi.name + ".restore")
        shutil.copy2(backup, staged)
        os.replace(staged, xpi)
        try:
            backup.unlink()
        except OSError:
            pass
        results.append((spec["name"], "restored"))
    return results


def find_theme_integrate():
    data_home = Path(os.environ.get("XDG_DATA_HOME") or (Path.home() / ".local" / "share"))
    candidates = [
        ROOT.parent.parent / "tools" / "theme-integrate.py",
        data_home / "klass" / "theme-integrate.py",
        Path("/usr/share/klass/theme-integrate.py"),
    ]
    return next((path for path in candidates if path.is_file()), None)


def sync_extension(profile):
    """Apply Klass Zen files/bridge only while the extension is enabled, else undo them."""
    profile = Path(profile)
    enabled = extension_enabled(profile)
    integrate = find_theme_integrate()
    if integrate is not None:
        try:
            subprocess.run(
                [sys.executable, str(integrate), "--sync-zen"],
                stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL,
                timeout=15,
                check=False,
            )
        except Exception:
            pass
    if enabled:
        results = patch_third_party_extensions(profile)
        apply_profile(profile)
    else:
        results = unpatch_third_party_extensions(profile)
        # Keep the defaults block written by theme-integrate so a running Zen
        # cannot overwrite the restored prefs on shutdown.
        undo_profile(profile, keep_defaults=True)
    return results


WATCH_UNIT = "klass-zen-extension-watch"


def installed_watch_root():
    return Path.home() / ".local" / "lib" / "zen-klass"


def systemd_user_dir():
    config_home = Path(os.environ.get("XDG_CONFIG_HOME") or (Path.home() / ".config"))
    return config_home / "systemd" / "user"


def install_watch_files():
    """Copy the patch helper and its bridge sources somewhere stable so the
    systemd path watcher keeps working independently of the source checkout."""
    target = installed_watch_root() / "tools"
    dest_helper = target / "install_helper.py"
    source_helper = ROOT / "tools" / "install_helper.py"
    target.mkdir(parents=True, exist_ok=True)
    if source_helper.resolve() != dest_helper.resolve():
        shutil.copy2(source_helper, dest_helper)
        dest_helper.chmod(0o755)
    source_bridges = ROOT / "tools" / "bridges"
    dest_bridges = target / "bridges"
    dest_bridges.mkdir(parents=True, exist_ok=True)
    if source_bridges.resolve() != dest_bridges.resolve():
        wanted = {bridge.name for bridge in source_bridges.glob("*.js")}
        for bridge in sorted(source_bridges.glob("*.js")):
            shutil.copy2(bridge, dest_bridges / bridge.name)
        for old_bridge in dest_bridges.glob("*.js"):
            if old_bridge.name not in wanted:
                try:
                    old_bridge.unlink()
                except OSError:
                    pass
    return dest_helper


def validate_managed_path(path):
    """Reject characters that cannot be represented safely in systemd units."""
    text = str(path)
    if not text:
        raise ValueError("empty path")
    for char in text:
        code = ord(char)
        if code < 0x20 or code == 0x7f or char in ('"',):
            raise ValueError("unsupported character in managed path: %r" % text)
    return text


def escape_systemd_path(path):
    """Escape a path for a systemd PathChanged= setting (specifiers and whitespace)."""
    text = validate_managed_path(path)
    out = []
    for char in text:
        if char in " \t":
            out.append("\\x%02x" % ord(char))
        elif char == "\\":
            out.append("\\\\")
        elif char == "%":
            out.append("%%")
        else:
            out.append(char)
    return "".join(out)


def systemd_quote(arg):
    """Quote one ExecStart= argument safely (systemd specifier expansion included)."""
    text = validate_managed_path(arg)
    escaped = (
        text.replace("%", "%%")
        .replace("\\", "\\\\")
        .replace('"', '\\"')
    )
    return '"%s"' % escaped


def install_watch_units(profile):
    profile = Path(profile).expanduser().resolve()
    validate_managed_path(str(profile))
    helper = install_watch_files()
    unit_dir = systemd_user_dir()
    unit_dir.mkdir(parents=True, exist_ok=True)
    extensions_dir = profile / "extensions"
    state_home = Path(os.environ.get("XDG_STATE_HOME") or (Path.home() / ".local" / "state"))
    watched = [
        extensions_dir,
        profile / "extensions.json",
        state_home / "klass" / "zen-enabled",
    ] + [
        extensions_dir / (ext_id + ".xpi") for ext_id in THIRD_PARTY_BRIDGES
    ]
    path_lines = "\n".join(
        "PathChanged=%s" % escape_systemd_path(path) for path in watched
    )
    path_unit = """[Unit]
Description=Sync Klass Zen integration after Zen extension changes

[Path]
%s
Unit=%s.service

[Install]
WantedBy=default.target
""" % (path_lines, WATCH_UNIT)
    exec_args = " ".join(
        systemd_quote(arg)
        for arg in (sys.executable, str(helper), "sync-extension", str(profile))
    )
    service_unit = """[Unit]
Description=Sync the Klass Zen integration with the extension enabled state

[Service]
Type=oneshot
ExecStart=%s
""" % (exec_args,)

    path_file = unit_dir / (WATCH_UNIT + ".path")
    service_file = unit_dir / (WATCH_UNIT + ".service")
    path_file.write_text(path_unit, encoding="utf-8")
    service_file.write_text(service_unit, encoding="utf-8")
    return path_file, service_file


def uninstall_watch_units():
    unit_dir = systemd_user_dir()
    for name in (WATCH_UNIT + ".path", WATCH_UNIT + ".service"):
        try:
            (unit_dir / name).unlink()
        except OSError:
            pass
    for wants in ("default.target.wants", "paths.target.wants"):
        try:
            (unit_dir / wants / (WATCH_UNIT + ".path")).unlink()
        except OSError:
            pass
    for candidate in (
        installed_watch_root() / "tools" / "install_helper.py",
        installed_watch_root() / "tools" / "bridges",
    ):
        try:
            if candidate.is_dir():
                shutil.rmtree(candidate)
            else:
                candidate.unlink()
        except OSError:
            pass
    try:
        (installed_watch_root() / "tools").rmdir()
    except OSError:
        pass


def main():
    parser = argparse.ArgumentParser()
    sub = parser.add_subparsers(dest="command", required=True)

    sub.add_parser("profile")
    p_package = sub.add_parser("package")
    p_package.add_argument("out")
    p_apply = sub.add_parser("apply-profile")
    p_apply.add_argument("profile")
    p_apply.add_argument(
        "--allow-unsigned",
        action="store_true",
        help="also write prefs needed for the opt-in patched Zen Internet bridge",
    )
    p_undo = sub.add_parser("undo-profile")
    p_undo.add_argument("profile")
    p_patch = sub.add_parser("patch-extensions")
    p_patch.add_argument("profile")
    p_unpatch = sub.add_parser("unpatch-extensions")
    p_unpatch.add_argument("profile")
    p_sync = sub.add_parser("sync-extension")
    p_sync.add_argument("profile")
    p_watch = sub.add_parser("install-watch")
    p_watch.add_argument("profile")
    sub.add_parser("uninstall-watch")
    sub.add_parser("register-host")
    sub.add_parser("unregister-host")

    args = parser.parse_args()
    if args.command == "profile":
        print(select_profile())
    elif args.command == "package":
        print(package_extension(args.out))
    elif args.command == "apply-profile":
        apply_profile(args.profile, allow_unsigned=args.allow_unsigned)
    elif args.command == "undo-profile":
        undo_profile(args.profile)
    elif args.command == "patch-extensions":
        for name, status in patch_third_party_extensions(args.profile):
            print("%s: %s" % (name, status))
    elif args.command == "unpatch-extensions":
        for name, status in unpatch_third_party_extensions(args.profile):
            print("%s: %s" % (name, status))
    elif args.command == "sync-extension":
        for name, status in sync_extension(args.profile):
            print("%s: %s" % (name, status))
    elif args.command == "install-watch":
        for path in install_watch_units(args.profile):
            print(path)
    elif args.command == "uninstall-watch":
        uninstall_watch_units()
    elif args.command == "register-host":
        print(register_host())
    elif args.command == "unregister-host":
        unregister_host()


if __name__ == "__main__":
    main()
