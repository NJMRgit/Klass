#!/usr/bin/env python3
"""KDE accent colour and icon-pack integration for Klass themes.

Usage:
    theme-kde.py --glass on|off --active R,G,B [--inactive R,G,B]
                 [--lightness 0..100] [--mode dark|light]
                 [--icons|--no-icons] [--kde-config PATH] [--state PATH]
                 [--no-notify]
    theme-kde.py --restore-all [--kde-config PATH] [--state PATH] [--no-notify]
    theme-kde.py --restore [--kde-config PATH] [--state PATH] [--no-notify]
    theme-kde.py --status [--kde-config PATH] [--state PATH]
    theme-kde.py --repair [--kde-config PATH] [--no-notify]
                 [--no-sync-icons] [--settle SECONDS]
    theme-kde.py --print-accent --active R,G,B [--lightness 0..100] [--mode dark|light]
    theme-kde.py --set-accent --active R,G,B [--inactive R,G,B]
                 [--lightness 0..100] [--no-notify]
    theme-kde.py --prepare-icons --glass on|off --active R,G,B [--inactive R,G,B]
                 [--lightness 0..100] [--no-notify]
    theme-kde.py --prewarm-script PATH [--prewarm-no-wait]

This helper carries the active Klass theme colour into the parts KDE does not
get from the generated colour scheme file:

  * Accent colour: derives a readable accent from the active theme colour
    (keeping its hue, raising its vividness and checking contrast against dark
    or light Klass surfaces), writes kdeglobals [General] AccentColor in
    KConfig's canonical "R,G,B" QColor format (KConfigGroup::readEntry<QColor>
    parses it to an opaque QColor; Qt's QColor::fromString alone does not),
    and notifies KDE/Plasma and the portal via KConfig's D-Bus ConfigChanged
    notification (`kwriteconfig6 --notify` when available, addressed to
    /kdeglobals). The colour scheme itself is not reapplied or reset, and
    plasma-apply-colorscheme is never called, so the active
    klass/klass-opaque scheme stays selected. xdg-desktop-portal (through
    kded's accent service) picks up the change live; no portal restart is
    needed.
  * Klass accent alpha repair: KDE's accent blender loses the alpha range
    when it blends a translucent accent over a translucent View background,
    storing 0 or 1 instead of 0-255 (Selection backgrounds/foregrounds and
    Button alternate background), and it sets Selection ForegroundActive to
    the accent itself, making selected text disappear on the accent-tinted
    selection. --repair restores the intended 70% accent blend opacity, opaque
    text and a readable ForegroundActive in the active Klass scheme. It is
    also run automatically after apply and by the klass-kde-repair path unit
    so System Settings applying a custom accent colour cannot leave Klass
    elements transparent or selected text unreadable.
  * Icon packs: supports Breeze, Papirus and a dynamic monochrome family.
    All follow the KDE colour scheme when AccentColor is set. When the selected
    theme belongs to a supported family, the matching light/dark variant is
    selected (breeze/breeze-dark, Papirus-Light/Papirus-Dark) without changing
    family. For installed Papirus packs, default blue folder symlinks are
    redirected to generated accent-coloured folder SVGs; original symlink
    targets and all generated files are recorded and restored exactly.
    Selecting char-white/char-black (when installed) or Klass-Mono creates and
    uses Klass-Mono, a derived monochrome copy with missing system icons filled
    from Breeze. The scheme's surface brightness and transparency are classified
    (dark/light/mixed) to derive a saturated, hue-preserving accent with contrast
    against that surface; the colour is baked explicitly into the SVGs because
    KIconLoader only resolves ColorScheme-* classes. Colour variants are cached
    per accent (built atomically while the active theme stays valid and prewarmed
    in the background for every mode) and removed on restore.

The previous AccentColor, icon theme selection and Papirus links/files are
kept in $XDG_STATE_HOME/klass/theme-kde.json (or --state) and restored by
--restore/--restore-all. Missing icon packs or unsupported icon themes are not
errors. Python standard library only.
"""
import argparse
import colorsys
import configparser
import contextlib
import fcntl
import hashlib
import importlib.util
import json
import math
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

SUPPORTED_THEME_VERSION = 1


def _design_tokens():
    path = Path(__file__).resolve().with_name("theme-tokens.py")
    try:
        spec = importlib.util.spec_from_file_location("klass_theme_tokens", str(path))
        if spec is None or spec.loader is None:
            return None
        module = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(module)
        return module
    except Exception:
        return None

# ---------------------------------------------------------------------------
# paths / small utilities


def home():
    return Path(os.path.expanduser("~"))


def xdg_config():
    return Path(os.environ.get("XDG_CONFIG_HOME") or (home() / ".config"))


def xdg_data():
    return Path(os.environ.get("XDG_DATA_HOME") or (home() / ".local/share"))


def xdg_state():
    return Path(os.environ.get("XDG_STATE_HOME") or (home() / ".local/state"))


def default_kde_config():
    return xdg_config() / "kdeglobals"


def default_state_path():
    return xdg_state() / "klass" / "theme-kde.json"


def _abs_path(path):
    return Path(os.path.abspath(os.path.expanduser(str(path))))


def _finite_float(value):
    try:
        number = float(value)
    except (TypeError, ValueError, OverflowError):
        return None
    return number if math.isfinite(number) else None


def clamp(value, low, high):
    return max(low, min(high, value))


def parse_color(value, fallback=None):
    """Parse (r,g,b), 'r,g,b[,a]', '#AARRGGBB' (Klass tint) or '#RRGGBB'."""
    if value is None or value == "":
        return fallback
    if isinstance(value, (tuple, list)):
        vals = [_finite_float(x) for x in value[:3]]
        if any(v is None for v in vals):
            return fallback
        return tuple(clamp(int(round(x)), 0, 255) for x in vals)
    text = str(value).strip()
    if not text:
        return fallback
    if text.startswith("#"):
        h = text.lstrip("#")
        if len(h) == 8:  # Klass tints are #AARRGGBB (alpha first)
            h = h[2:]
        if len(h) == 3:
            h = "".join(c * 2 for c in h)
        if len(h) != 6:
            return fallback
        try:
            return (int(h[0:2], 16), int(h[2:4], 16), int(h[4:6], 16))
        except Exception:
            return fallback
    parts = [p.strip() for p in text.split(",")]
    if len(parts) >= 3:
        vals = [_finite_float(x) for x in parts[:3]]
        if any(v is None for v in vals):
            return fallback
        return tuple(clamp(int(round(x)), 0, 255) for x in vals)
    return fallback


def fmt_rgb(rgb):
    return "%d,%d,%d" % tuple(clamp(int(round(x)), 0, 255) for x in rgb[:3])


def mix(a, b, amount):
    value = _finite_float(amount)
    if value is None:
        value = 0.0
    amount = clamp(value, 0.0, 1.0)
    return tuple(int(round(a[i] * (1.0 - amount) + b[i] * amount)) for i in range(3))


def _linear_channel(value):
    c = value / 255.0
    return c / 12.92 if c <= 0.04045 else ((c + 0.055) / 1.055) ** 2.4


def relative_luminance(rgb):
    r, g, b = rgb[:3]
    return 0.2126 * _linear_channel(r) + 0.7152 * _linear_channel(g) + 0.0722 * _linear_channel(b)


def contrast_ratio(a, b):
    la, lb = relative_luminance(a), relative_luminance(b)
    hi, lo = max(la, lb), min(la, lb)
    return (hi + 0.05) / (lo + 0.05)


def resolve_lightness(light=False, lightness=None, mode="dark"):
    if lightness is None:
        return 100 if (light or mode == "light") else 0
    value = _finite_float(lightness)
    if value is None:
        return 100 if (light or mode == "light") else 0
    try:
        return clamp(int(round(value)), 0, 100)
    except (TypeError, ValueError, OverflowError):
        return 100 if (light or mode == "light") else 0


def derive_accent(active, inactive=None, lightness=None, mode="dark", light=False):
    """Return a vivid, readable accent (r,g,b) derived from the active theme colour.

    Hue is preserved. Saturation is lifted for chromatic inputs so a muted mode
    colour becomes a usable accent; neutral inputs stay neutral. Lightness is
    chosen for contrast against Klass's dark (35,35,35) or light tinted surface.
    The inactive colour is accepted for API symmetry/fallback only.
    """
    source = parse_color(active)
    if source is None:
        source = parse_color(inactive, (76, 91, 91))
    level = resolve_lightness(light, lightness, mode)
    use_light = level >= 50
    r, g, b = (c / 255.0 for c in source)
    h, l, s = colorsys.rgb_to_hls(r, g, b)

    if s >= 0.04:
        s = clamp(max(s, 0.48), 0.48, 0.95)
    else:
        s = min(s, 0.20)

    if use_light:
        # The opaque light scheme tints Window with 47% of the mode colour.
        # Keep the accent dark enough to read as text too (s2udio uses it as
        # its text colour).
        surface = mix((255, 255, 255), source, 0.47)
        target_l = clamp(l, 0.30, 0.42)
        cand = tuple(int(round(c * 255)) for c in colorsys.hls_to_rgb(h, target_l, s))
        while contrast_ratio(cand, surface) < 4.8 and target_l > 0.08:
            target_l -= 0.01
            cand = tuple(int(round(c * 255)) for c in colorsys.hls_to_rgb(h, target_l, s))
    else:
        surface = (35, 35, 35)
        target_l = clamp(l, 0.54, 0.68)
        cand = tuple(int(round(c * 255)) for c in colorsys.hls_to_rgb(h, target_l, s))
        while contrast_ratio(cand, surface) < 4.5 and target_l < 0.84:
            target_l += 0.01
            cand = tuple(int(round(c * 255)) for c in colorsys.hls_to_rgb(h, target_l, s))
    return tuple(clamp(int(round(c)), 0, 255) for c in cand)


# ---------------------------------------------------------------------------
# KConfig read/write (kwriteconfig6 when present, small INI fallback)


def _strip_ini_value(raw):
    value = raw.strip()
    if len(value) >= 2 and value[0] in ('"', "'") and value[-1] == value[0]:
        value = value[1:-1]
    return value


def ini_read_key(path, group, key):
    """Return (value or None, had_key). Values are returned unescaped."""
    path = Path(path)
    try:
        with open(path, encoding="utf-8", errors="replace") as f:
            lines = f.readlines()
    except OSError:
        return None, False
    current = None
    found = None
    for line in lines:
        stripped = line.strip()
        if stripped.startswith("[") and "]" in stripped:
            end = stripped.rfind("]")
            current = stripped[1:end]
            continue
        if current != group or not stripped or stripped.startswith("#") or stripped.startswith(";"):
            continue
        if "=" not in line:
            continue
        k, v = line.split("=", 1)
        if k.strip() == key:
            found = _strip_ini_value(v.rstrip("\r\n"))
    return (found, found is not None)


def _ini_has_entries(path):
    try:
        with open(path, encoding="utf-8", errors="replace") as f:
            for line in f:
                stripped = line.strip()
                if not stripped or stripped.startswith("#") or stripped.startswith(";"):
                    continue
                if stripped.startswith("[") and stripped.endswith("]"):
                    continue
                if "=" in stripped:
                    return True
    except OSError:
        return False
    return False


def _atomic_write_text(path, text, mode=None):
    target = Path(path).resolve(strict=False)
    target.parent.mkdir(parents=True, exist_ok=True)
    try:
        old_stat = target.stat()
    except OSError:
        old_stat = None
    if mode is None:
        mode = (old_stat.st_mode & 0o7777) if old_stat is not None else 0o600
    fd, tmp_name = tempfile.mkstemp(prefix="." + target.name + ".", suffix=".tmp", dir=str(target.parent))
    tmp = Path(tmp_name)
    fd_owned = True
    try:
        os.fchmod(fd, mode)
        if old_stat is not None:
            try:
                os.fchown(fd, old_stat.st_uid, old_stat.st_gid)
            except OSError:
                pass
        with os.fdopen(fd, "w", encoding="utf-8", errors="surrogateescape") as f:
            fd_owned = False
            f.write(text)
            f.flush()
            os.fsync(f.fileno())
        os.replace(tmp, target)
        tmp = None
    finally:
        if fd_owned:
            try:
                os.close(fd)
            except OSError:
                pass
        if tmp is not None:
            try:
                tmp.unlink()
            except OSError:
                pass


def _ini_edit_key(path, group, key, value):
    """Set value, or delete key when value is None. Preserve unrelated lines."""
    path = Path(path)
    try:
        with open(path, encoding="utf-8", errors="replace") as f:
            lines = f.readlines()
    except OSError:
        lines = []
    if lines and not lines[-1].endswith(("\n", "\r")):
        lines[-1] += "\n"

    group_start = None
    group_end = len(lines)
    for i, line in enumerate(lines):
        stripped = line.strip()
        if stripped.startswith("[") and "]" in stripped:
            name = stripped[1:stripped.rfind("]")]
            if group_start is not None:
                group_end = i
                break
            if name == group:
                group_start = i
    if group_start is None:
        if value is None:
            return
        if lines and lines[-1].strip():
            lines.append("\n")
        lines.append("[%s]\n" % group)
        lines.append("%s=%s\n" % (key, value))
        _atomic_write_text(path, "".join(lines))
        return

    key_index = None
    for i in range(group_start + 1, group_end):
        line = lines[i]
        stripped = line.strip()
        if not stripped or stripped.startswith("#") or stripped.startswith(";"):
            continue
        if "=" in line and line.split("=", 1)[0].strip() == key:
            key_index = i
    if value is None:
        if key_index is not None:
            del lines[key_index]
    elif key_index is not None:
        eol = "\r\n" if lines[key_index].endswith("\r\n") else "\n"
        lines[key_index] = "%s=%s%s" % (key, value, eol)
    else:
        lines.insert(group_end, "%s=%s\n" % (key, value))
    _atomic_write_text(path, "".join(lines))


def _kwriteconfig_available():
    return shutil.which("kwriteconfig6") or shutil.which("kwriteconfig5")


def _kwriteconfig_args(path, notify):
    """Use the bare config name for the real kdeglobals so D-Bus notify works.

    KConfig's notification signal is addressed at /kdeglobals and only emitted
    by kwriteconfig for a config name (not an absolute --file path).
    """
    path = _abs_path(path)
    env = os.environ.copy()
    config_arg = str(path)
    if path == _abs_path(default_kde_config()) and path.name == "kdeglobals":
        env["XDG_CONFIG_HOME"] = str(path.parent)
        config_arg = "kdeglobals"
    args = [config_arg, bool(notify and config_arg == "kdeglobals")]
    return args, env


def kconfig_write(path, group, key, value, notify=True):
    """Write/delete a key in a KConfig file, notifying live watchers if possible."""
    path = _abs_path(path)
    current, had = ini_read_key(path, group, key)
    if value is None:
        if not had:
            return False
    elif current == value:
        return False

    kw = _kwriteconfig_available()
    wrote = False
    if kw:
        (config_arg, do_notify), env = _kwriteconfig_args(path, notify)
        cmd = [kw, "--file", config_arg, "--group", group, "--key", key]
        if do_notify:
            cmd.append("--notify")
        if value is None:
            cmd.append("--delete")
        else:
            cmd.append(value)
        try:
            path.parent.mkdir(parents=True, exist_ok=True)
            result = subprocess.run(cmd, env=env, stdout=subprocess.DEVNULL,
                                    stderr=subprocess.DEVNULL, check=False)
            wrote = result.returncode == 0
        except OSError:
            wrote = False
    if not wrote:
        _ini_edit_key(path, group, key, value)

    check, now_had = ini_read_key(path, group, key)
    if value is None:
        if now_had:
            raise RuntimeError("could not delete %s [%s] in %s" % (key, group, path))
    elif check != value:
        raise RuntimeError("could not write %s [%s] in %s" % (key, group, path))
    return True


# ---------------------------------------------------------------------------
# Klass accent alpha repair


def _rgba_components(value):
    """Parse KConfig's ''r,g,b[,a]'' colour into (r, g, b, a), or None."""
    parts = [part.strip() for part in str(value).split(",")]
    if len(parts) not in (3, 4):
        return None
    nums = [_finite_float(part) for part in parts]
    if any(v is None for v in nums):
        return None
    vals = [clamp(int(round(v)), 0, 255) for v in nums]
    if len(vals) == 3:
        vals.append(255)
    return tuple(vals)


def _color_scheme_file(scheme):
    if not isinstance(scheme, str):
        return None
    scheme = scheme.strip()
    if (not scheme or scheme in (".", "..")
            or Path(scheme).name != scheme
            or not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9._-]{0,127}", scheme)):
        return None
    name = scheme if scheme.endswith(".colors") else scheme + ".colors"
    if Path(name).name != name:
        return None
    dirs = [xdg_data() / "color-schemes"]
    data_dirs = os.environ.get("XDG_DATA_DIRS", "/usr/local/share:/usr/share")
    for raw in data_dirs.split(":"):
        if raw:
            dirs.append(Path(raw) / "color-schemes")
    for directory in dirs:
        path = directory / name
        if path.is_file():
            return path
    return None


def _read_scheme_colors(path):
    parser = configparser.ConfigParser(interpolation=None)
    parser.optionxform = str
    try:
        with open(path, encoding="utf-8", errors="replace") as f:
            parser.read_file(f)
    except (OSError, configparser.Error):
        return {}
    colors = {}
    for section in parser.sections():
        if not section.startswith("Colors:"):
            continue
        for key, value in parser.items(section):
            rgba = _rgba_components(value)
            if rgba is not None:
                colors[(section, key)] = rgba
    return colors


def sync_mono_icon_theme(config_path, notify=True):
    """Keep the versioned Klass-Mono icon theme in sync with accent/brightness.

    Setting [Icons] Theme to a new versioned directory name also makes running
    Plasma/Qt apps (including the tray) drop cached pixmaps and reload icons.
    Serialized with a lock so the repair service and theme-integrate cannot
    recolour the same 100+ MB icon tree concurrently or from a half-applied
    palette.
    """
    with mono_icon_lock():
        return _sync_mono_icon_theme(config_path, notify=notify)


def _sync_mono_icon_theme(config_path, notify=True):
    icon_theme, _ = ini_read_key(config_path, "Icons", "Theme")
    if not icon_theme or theme_family(icon_theme) != "mono":
        return False
    accent_raw, _ = ini_read_key(config_path, "General", "AccentColor")
    accent_rgb = parse_color(accent_raw)
    if accent_rgb is None:
        return False
    profile = theme_surface_profile(config_path)
    icon_color = mono_icon_color(accent_rgb, profile)
    installed = installed_icon_themes()
    warnings = []
    changed, mono_dir = ensure_klass_mono(installed, warnings, icon_color)
    if mono_dir:
        new_theme = Path(mono_dir).name
        if new_theme != icon_theme:
            kconfig_write(config_path, "Icons", "Theme", new_theme, notify=notify)
            changed = True
    if changed and mono_dir and notify:
        notify_icon_caches([mono_dir])
        restart_plasma_shell()
    return changed


def notify_palette_changed():
    """Broadcast the palette change KDE apps listen to (plasma-apply-colorscheme emits the same signal).

    Writing kdeglobals only sends KConfig's ConfigChanged; several running Qt/KDE apps keep their old QPalette
    (notably selected-item highlight/text and checked-button icons) until /KGlobalSettings notifyChange arrives.
    After repairing the accent-blended roles we must repeat it, or the app shows the broken intermediate palette
    until it is restarted.
    """
    commands = (
        ["dbus-send", "--session", "--type=signal",
         "/KGlobalSettings", "org.kde.KGlobalSettings.notifyChange", "int32:0", "int32:0"],
        ["gdbus", "emit", "--session", "--object-path", "/KGlobalSettings",
         "--signal", "org.kde.KGlobalSettings.notifyChange", "0", "0"],
    )
    for cmd in commands:
        if not shutil.which(cmd[0]):
            continue
        try:
            subprocess.run(cmd, check=False, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=2)
            return True
        except Exception:
            pass
    return False


def repair_klass_accent_alphas(kde_config=None, notify=True, sync_icons=True):
    """Repair KDE's accent-blender alpha bug in the active translucent scheme.

    plasma-apply-colorscheme / the Colors KCM blends accent roles over the
    View background. Its transparent-input path computes a 0-1 alpha but
    stores it as the 0-255 KConfig alpha, so translucent Klass colours end
    up at alpha 0 or 1 (completely transparent). Only the accent-written
    roles are touched, and only when the containing scheme really has a
    translucent View background. It also fixes Selection ForegroundActive
    contrast for opaque and translucent schemes alike. Returns
    [(group, key, old, new)].
    """
    config_path = _abs_path(kde_config if kde_config else default_kde_config())
    if sync_icons:
        try:
            sync_mono_icon_theme(config_path, notify=notify)
        except Exception:
            pass
    scheme, _had = ini_read_key(config_path, "General", "ColorScheme")
    scheme_path = _color_scheme_file(scheme)
    if scheme_path is None:
        return []
    source = _read_scheme_colors(scheme_path)
    view_source = source.get(("Colors:View", "BackgroundNormal"))
    if view_source is None:
        return []
    translucent = view_source[3] < 255
    repairs = []
    if translucent:
        # Use the current View alpha when present; KDE keeps that key unchanged.
        view_current, _ = ini_read_key(config_path, "Colors:View", "BackgroundNormal")
        view_rgba = _rgba_components(view_current) if view_current is not None else None
        view_alpha = view_rgba[3] if view_rgba is not None else view_source[3]
        # KDE's blender intended local alpha 0.7 + (1 - 0.7) * transparent-role
        # alpha, converted back to KConfig's 0-255 range.
        target_background_alpha = clamp(int(round((0.7 + 0.3 * view_alpha / 255.0) * 255.0)), 0, 255)

        background_keys = (
            ("Colors:Selection", "BackgroundNormal"),
            ("Colors:Selection", "BackgroundAlternate"),
            ("Colors:Button", "BackgroundAlternate"),
        )
        for section, key in background_keys:
            original = source.get((section, key))
            if original is None or original[3] <= 1:
                continue
            current, _ = ini_read_key(config_path, section, key)
            if current is None:
                continue
            rgba = _rgba_components(current)
            if rgba is None or rgba[3] not in (0, 1):
                continue
            new_value = "%d,%d,%d" % rgba[:3]
            if target_background_alpha < 255:
                new_value += ",%d" % target_background_alpha
            repairs.append((section, key, current, new_value))

        for (section, key), original in source.items():
            if section != "Colors:Selection" or not key.startswith("Foreground"):
                continue
            if original[3] <= 1:
                continue
            current, _ = ini_read_key(config_path, section, key)
            if current is None:
                continue
            rgba = _rgba_components(current)
            if rgba is None or rgba[3] not in (0, 1):
                continue
            repairs.append((section, key, current, "%d,%d,%d" % rgba[:3]))

    def _effective(section, key):
        for sec, k, _old, new in reversed(repairs):
            if sec == section and k == key:
                return _rgba_components(new)
        raw, _ = ini_read_key(config_path, section, key)
        return _rgba_components(raw) if raw is not None else None

    def _append_repair(section, key, new_value):
        if any(sec == section and k == key for sec, k, _old, _new in repairs):
            return
        current, _ = ini_read_key(config_path, section, key)
        if current is not None:
            repairs.append((section, key, current, new_value))

    def _composite(rgba, base=(35, 35, 35)):
        if rgba[3] >= 255:
            return tuple(rgba[:3])
        f = rgba[3] / 255.0
        return tuple(int(round(rgba[i] * f + base[i] * (1.0 - f))) for i in range(3))

    def _readable_ink(background):
        white, black = (255, 255, 255), (0, 0, 0)
        return "255,255,255" if contrast_ratio(white, background) >= contrast_ratio(black, background) else "0,0,0"

    # Composite translucent roles over the actual window base before judging contrast. The accent blender compares
    # the raw RGB and can pick black ink for a 70%-alpha accent highlight over a dark translucent window, making
    # selected items unreadable; the same accent colour as ForegroundActive on that highlight hides checked icons.
    window_bg = _rgba_components(ini_read_key(config_path, "Colors:Window", "BackgroundNormal")[0] or "")
    base = tuple(window_bg[:3]) if window_bg is not None and window_bg[3] >= 200 else (35, 35, 35)

    selection = _effective("Colors:Selection", "BackgroundNormal")
    if selection is not None:
        bg = _composite(selection, base)
        ink = _readable_ink(bg)
        for key in ("ForegroundNormal", "ForegroundActive", "ForegroundInactive"):
            fg = _effective("Colors:Selection", key)
            if fg is None:
                continue
            if fg[3] < 255 or contrast_ratio(fg[:3], bg) < 4.5:
                _append_repair("Colors:Selection", key, ink)

    if translucent:
        button_bg = _effective("Colors:Button", "BackgroundNormal")
        if (button_bg is not None and button_bg[3] < 255
                and (max(button_bg[:3]) <= 8
                     or (button_bg[:3] == (55, 59, 66) and button_bg[3] > 60))):
            # Pure-black low-alpha Button fills paint slider grooves, radio/check handles and sunken frames black.
            # Keep the low alpha (transparent buttons/headers) while giving those fills a neutral slate RGB.
            _append_repair("Colors:Button", "BackgroundNormal", "55,59,66,45")
    button_alt = _effective("Colors:Button", "BackgroundAlternate")
    if button_alt is not None:
        bg = _composite(button_alt, base)
        ink = _readable_ink(bg)
        for key in ("ForegroundNormal", "ForegroundActive"):
            fg = _effective("Colors:Button", key)
            if fg is not None and (fg[3] < 255 or contrast_ratio(fg[:3], bg) < 4.5):
                _append_repair("Colors:Button", key, ink)

    for section, key, old_value, new_value in repairs:
        kconfig_write(config_path, section, key, new_value, notify=notify)
    if repairs and notify:
        notify_palette_changed()
    return repairs


# ---------------------------------------------------------------------------
# state


def load_state(path):
    try:
        with open(path, encoding="utf-8") as f:
            data = json.load(f)
        if isinstance(data, dict):
            configs = data.get("configs")
            papirus = data.get("papirus")
            data["version"] = data.get("version", SUPPORTED_THEME_VERSION)
            data["configs"] = configs if isinstance(configs, dict) else {}
            data["papirus"] = papirus if isinstance(papirus, dict) else {}
            if "mono" in data and not isinstance(data.get("mono"), dict):
                data.pop("mono", None)
            return data
    except (OSError, ValueError, TypeError):
        pass
    return {"version": SUPPORTED_THEME_VERSION, "configs": {}, "papirus": {}}


def state_is_empty(state):
    return not state.get("configs") and not state.get("papirus") and not state.get("mono")


def save_state(path, state):
    path = Path(path)
    if state_is_empty(state):
        try:
            path.unlink()
        except FileNotFoundError:
            pass
        return
    text = json.dumps(state, indent=2, sort_keys=True) + "\n"
    try:
        existing = path.read_text(encoding="utf-8")
        if existing == text:
            return
    except OSError:
        pass
    _atomic_write_text(path, text, 0o600)


@contextlib.contextmanager
def state_lock(path):
    path = Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    lock_path = path.with_name(".%s.lock" % path.name)
    handle = open(lock_path, "a")
    try:
        try:
            fcntl.flock(handle.fileno(), fcntl.LOCK_EX)
        except OSError:
            pass
        yield
    finally:
        handle.close()


_MONO_LOCK_DEPTH = 0


@contextlib.contextmanager
def mono_icon_lock():
    """Serialize Klass-Mono generation/recolouring across helper processes.

    Reentrant within one process: theme-integrate holds it for the whole
    transition while the embedded KDE helper calls into apply().
    """
    global _MONO_LOCK_DEPTH
    if _MONO_LOCK_DEPTH > 0:
        _MONO_LOCK_DEPTH += 1
        try:
            yield
        finally:
            _MONO_LOCK_DEPTH -= 1
        return
    lock_path = xdg_state() / "klass" / ".theme-kde-icons.lock"
    lock_path.parent.mkdir(parents=True, exist_ok=True)
    handle = open(lock_path, "a")
    try:
        try:
            fcntl.flock(handle.fileno(), fcntl.LOCK_EX)
        except OSError:
            pass
        _MONO_LOCK_DEPTH = 1
        try:
            yield
        finally:
            _MONO_LOCK_DEPTH = 0
    finally:
        handle.close()


def integration_in_progress():
    """True while a theme-integrate process holds the shared transition lock."""
    path = xdg_state() / "klass" / "theme-transition.lock"
    if not path.exists():
        return False
    handle = open(path, "a")
    try:
        try:
            fcntl.flock(handle.fileno(), fcntl.LOCK_EX | fcntl.LOCK_NB)
        except OSError:
            return True
        try:
            fcntl.flock(handle.fileno(), fcntl.LOCK_UN)
        except OSError:
            pass
        return False
    finally:
        handle.close()


def _config_signature(path):
    try:
        st = os.stat(path)
        return (st.st_dev, st.st_ino, st.st_size, st.st_mtime_ns)
    except OSError:
        return None


def wait_for_config_settle(kde_config=None, settle=0.0):
    """Wait until kdeglobals has been quiet for `settle` seconds.

    Theme switches write the colour scheme and accent in several steps. A
    short quiet period lets those writes (and the integration helper's final
    palette/icon sync) finish before the path-triggered repair runs, so it
    works from the final state instead of recolouring the icon theme for an
    intermediate state. The wait is capped so a continuously edited config
    cannot keep the unit running forever.
    """
    settle_value = _finite_float(settle)
    if settle_value is None or settle_value <= 0:
        return
    config_path = _abs_path(kde_config if kde_config else default_kde_config())
    settle = min(settle_value, 10.0)
    started = time.monotonic()
    deadline = started + settle + 10.0
    signature = _config_signature(config_path)
    stable_since = started
    while time.monotonic() < deadline:
        time.sleep(0.05)
        current = _config_signature(config_path)
        if current != signature:
            signature = current
            stable_since = time.monotonic()
        elif time.monotonic() - stable_since >= settle:
            return


# ---------------------------------------------------------------------------
# supported icon packs

# Family -> theme variants. "auto"/neutral variants are only used when a
# pack has no explicit light/dark counterpart selected.
ICON_PACKS = {
    "breeze": {
        "name": "Breeze",
        "themes": {"breeze": "light", "breeze-dark": "dark"},
        "preferred": {"light": "breeze", "dark": "breeze-dark"},
        "recolor": None,
    },
    "papirus": {
        "name": "Papirus",
        "themes": {
            "Papirus": "neutral",
            "Papirus-Dark": "dark",
            "Papirus-Light": "light",
        },
        "preferred": {"light": "Papirus-Light", "dark": "Papirus-Dark"},
        "recolor": "papirus",
    },
    "mono": {
        "name": "Klass Mono",
        "themes": {
            "Klass-Mono": "dark",
            "char-white": "dark",
            "char-black": "light",
        },
        "preferred": {"light": "Klass-Mono", "dark": "Klass-Mono"},
        "recolor": "mono",
    },
}

PAPIRUS_THEMES = ("Papirus", "Papirus-Dark", "Papirus-Light")

PAPIRUS_ACCENT_PREFIX = "folder-klass-accent"
# Papirus stores Home/Desktop and their open variants as user-blue-*.svg
# rather than folder-blue-*.svg; recolour those too so every Places folder
# follows the accent.
PAPIRUS_ACCENT_PREFIXES = {
    "folder-blue": PAPIRUS_ACCENT_PREFIX,
    "user-blue": "user-klass-accent",
}

# Papirus's default blue folder palette: main body, shaded back/back edge and
# dark detail. Generated accent SVGs replace these with a ramp from accent.
PAPIRUS_BLUE_COLORS = {
    "#5294e2": 0.0,   # main folder body -> accent
    "#4877b1": 0.20,  # shaded back -> accent darkened 20%
    "#1d344f": 0.65,  # dark details -> accent darkened 65%
}

BLUE_FOLDER_TARGET_RE = re.compile(r"^(folder-blue|user-blue)((?:-[^/]+)?\.svg)$")
HEX_COLOR_RE = re.compile(r"#[0-9A-Fa-f]{6}")


def icon_data_dirs():
    dirs = [xdg_data() / "icons", home() / ".icons"]
    raw = os.environ.get("XDG_DATA_DIRS", "/usr/local/share:/usr/share")
    for entry in raw.split(":"):
        if entry:
            dirs.append(Path(entry) / "icons")
    result = []
    seen = set()
    for d in dirs:
        key = os.path.abspath(str(d))
        if key not in seen:
            seen.add(key)
            result.append(Path(key))
    return result


def installed_icon_themes():
    """Map theme name -> first matching directory containing index.theme."""
    themes = {}
    for base in icon_data_dirs():
        try:
            entries = list(base.iterdir())
        except OSError:
            continue
        for entry in entries:
            if entry.name in themes:
                continue
            try:
                if entry.is_dir() and (entry / "index.theme").is_file():
                    themes[entry.name] = entry
            except OSError:
                continue
    return themes


def theme_family(theme_name):
    if not theme_name:
        return None
    for family, info in ICON_PACKS.items():
        if theme_name in info["themes"]:
            return family
    if theme_name.startswith(KLASS_MONO_NAME + "-"):
        return "mono"
    return None


def preferred_theme(family, use_light, installed):
    info = ICON_PACKS[family]
    wanted = info["preferred"].get("light" if use_light else "dark")
    if wanted and wanted in installed:
        return wanted
    # Fall back to another variant of the same family, never another family.
    for name, variant in info["themes"].items():
        if name in installed and variant == ("light" if use_light else "dark"):
            return name
    for name in info["themes"]:
        if name in installed:
            return name
    return None


def _generated_name(original_target):
    m = BLUE_FOLDER_TARGET_RE.match(original_target)
    if not m:
        return None
    return PAPIRUS_ACCENT_PREFIXES[m.group(1)] + m.group(2)


def _original_from_generated(target):
    if not target.endswith(".svg"):
        return None
    for original_prefix, generated_prefix in PAPIRUS_ACCENT_PREFIXES.items():
        if target.startswith(generated_prefix):
            return original_prefix + target[len(generated_prefix):]
    return None


def _recolor_svg(text, accent):
    tm = _design_tokens()
    folder_accent = accent
    if tm is not None:
        # Folders take the wallpaper accent colour, slightly darkened (10%
        # black), so they sit just below the surrounding surfaces.
        folder_accent = mix(accent, (0, 0, 0), tm.COLORFUL_FOLDER_DARKEN)

    def replace(match):
        raw = match.group(0)
        key = raw.lower()
        if key not in PAPIRUS_BLUE_COLORS:
            return raw
        shade = PAPIRUS_BLUE_COLORS[key]
        rgb = folder_accent if shade == 0.0 else mix(folder_accent, (0, 0, 0), shade)
        return "#%02x%02x%02x" % rgb
    return HEX_COLOR_RE.sub(replace, text)


KLASS_MONO_NAME = "Klass-Mono"
KLASS_MONO_MARKER = ".klass-mono.json"
KLASS_MONO_VERSION = 4
MONO_SOURCE_THEMES = ("char-white", "char-black")
MONO_FALLBACK_THEMES = ("breeze", "breeze-dark")
COLOR_CLASS_RE = re.compile(rb"ColorScheme-[A-Za-z0-9_-]+")
KLASS_ICON_CLASS = b"Klass-Accent"
KLASS_ICON_COLOR_RE = re.compile(
    rb"(\.Klass-Accent\s*\{[^}]*?\bcolor\s*:\s*)#[0-9A-Fa-f]{3,8}")


def _mono_source(installed):
    for name in MONO_SOURCE_THEMES:
        root = installed.get(name)
        if root is not None:
            return name, Path(root)
    return None, None


def theme_surface_profile(kde_config=None):
    """Classify how bright the active colour scheme is, including transparent ones.

    Klass stores translucent BackgroundNormal/RGB tints (often alpha 1) and
    relies on light foreground text; opaque light schemes store bright opaque
    surfaces and dark text. Combining the tint luminance, foreground polarity
    and surface opacity gives a stable dark/light/mixed classification for
    choosing readable monochrome icon colours.
    """
    config_path = _abs_path(kde_config if kde_config else default_kde_config())
    weighted = (
        ("Colors:Window", 3.0),
        ("Colors:View", 3.0),
        ("Colors:Header", 1.0),
        ("Colors:Button", 1.0),
        ("Colors:Tooltip", 1.0),
        ("Colors:Complementary", 1.0),
    )
    surface_rgb_sum = [0.0, 0.0, 0.0]
    surface_lum_sum = 0.0
    weight_sum = 0.0
    fg_lum_values = []
    alpha_values = []
    for section, weight in weighted:
        bg_raw, _ = ini_read_key(config_path, section, "BackgroundNormal")
        bg = _rgba_components(bg_raw) if bg_raw is not None else None
        if bg is not None:
            surface_lum_sum += weight * relative_luminance(bg[:3])
            for i in range(3):
                surface_rgb_sum[i] += weight * bg[i]
            weight_sum += weight
            if section in ("Colors:Window", "Colors:View", "Colors:Header", "Colors:Button"):
                alpha_values.append(bg[3] / 255.0)
        fg_raw, _ = ini_read_key(config_path, section, "ForegroundNormal")
        fg = _rgba_components(fg_raw) if fg_raw is not None else None
        if fg is not None:
            fg_lum_values.append(relative_luminance(fg[:3]))
    if weight_sum <= 0:
        surface_rgb = (35, 35, 35)
        surface_lum = relative_luminance(surface_rgb)
    else:
        surface_rgb = tuple(round(v / weight_sum) for v in surface_rgb_sum)
        surface_lum = surface_lum_sum / weight_sum
    fg_lum = sum(fg_lum_values) / len(fg_lum_values) if fg_lum_values else (
        0.9 if surface_lum < 0.35 else 0.05
    )
    opacity = sum(alpha_values) / len(alpha_values) if alpha_values else 0.0
    transparency = clamp(1.0 - opacity, 0.0, 1.0)
    brightness = clamp(0.55 * surface_lum + 0.45 * (1.0 - fg_lum), 0.0, 1.0)
    if brightness < 0.35:
        kind = "dark"
    elif brightness > 0.65:
        kind = "light"
    else:
        kind = "mixed"
    return {
        "kind": kind,
        "brightness": round(brightness, 4),
        "transparency": round(transparency, 4),
        "surface_rgb": surface_rgb,
        "surface_luminance": round(surface_lum, 4),
        "foreground_luminance": round(fg_lum, 4),
    }


def mono_icon_color(accent, profile=None):
    """Return a saturated, readable icon colour for the classified surface.

    Keeps the accent hue, raises saturation for chromatic accents, and moves
    lightness away from the surface: brighter (and more so when the theme is
    translucent) on dark themes, darker on light themes, or whichever direction
    gives better contrast on mixed surfaces. Contrast is checked against the
    scheme's surface colour before returning.
    """
    rgb = parse_color(accent, (76, 91, 91))
    profile = profile or {}
    kind = profile.get("kind", "dark")
    transparency = clamp(float(profile.get("transparency", 0.0)), 0.0, 1.0)
    surface = profile.get("surface_rgb", (35, 35, 35))
    surface = tuple(clamp(int(round(v)), 0, 255) for v in surface[:3])
    r, g, b = (c / 255.0 for c in rgb)
    h, l, s = colorsys.rgb_to_hls(r, g, b)
    if s >= 0.04:
        s = clamp(max(s, 0.60) + 0.06 * transparency, 0.55, 0.95)
    else:
        s = clamp(s, 0.0, 0.25)

    def candidate(lightness):
        return tuple(clamp(int(round(c * 255)), 0, 255)
                     for c in colorsys.hls_to_rgb(h, lightness, s))

    if kind == "dark":
        target = clamp(max(l, 0.56 + 0.12 * transparency), 0.56, 0.72)
        while target < 0.82 and contrast_ratio(candidate(target), surface) < 4.5:
            target += 0.01
        choice = candidate(target)
    elif kind == "light":
        target = clamp(min(l, 0.36 - 0.04 * transparency), 0.22, 0.40)
        while target > 0.10 and contrast_ratio(candidate(target), surface) < 4.5:
            target -= 0.01
        choice = candidate(target)
    else:
        light_target = clamp(max(l, 0.55 + 0.08 * transparency), 0.55, 0.72)
        while light_target < 0.82 and contrast_ratio(candidate(light_target), surface) < 4.5:
            light_target += 0.01
        dark_target = clamp(min(l, 0.36), 0.22, 0.42)
        while dark_target > 0.10 and contrast_ratio(candidate(dark_target), surface) < 4.5:
            dark_target -= 0.01
        light_candidate = candidate(light_target)
        dark_candidate = candidate(dark_target)
        choice = (light_candidate
                  if contrast_ratio(light_candidate, surface) >= contrast_ratio(dark_candidate, surface)
                  else dark_candidate)
    return tuple(choice)


def _mono_marker(source_name, source_root, icon_color):
    index = source_root / "index.theme"
    try:
        stat = index.stat()
        mtime_ns = stat.st_mtime_ns
        size = stat.st_size
    except OSError:
        mtime_ns = -1
        size = -1
    return {
        "version": KLASS_MONO_VERSION,
        "source": source_name,
        "index_mtime_ns": mtime_ns,
        "index_size": size,
        "icon_color": "%d,%d,%d" % tuple(icon_color[:3]),
    }


def _mono_fallback_source(installed):
    for name in MONO_FALLBACK_THEMES:
        root = installed.get(name)
        if root is not None:
            return name, Path(root)
    return None, None


def _merge_missing_tree(src, dst):
    """Copy entries from src into dst only where dst has no entry yet."""
    try:
        entries = list(os.scandir(src))
    except OSError:
        return
    for entry in entries:
        name = entry.name
        if entry.path == str(src):
            continue
        target = dst / name
        try:
            if entry.is_symlink():
                if not os.path.lexists(target):
                    os.symlink(os.readlink(entry.path), target)
                continue
            if entry.is_dir(follow_symlinks=False):
                if not os.path.lexists(target):
                    shutil.copytree(entry.path, target, symlinks=True,
                                    ignore=shutil.ignore_patterns("icon-theme.cache", KLASS_MONO_MARKER))
                elif target.is_dir() and not target.is_symlink():
                    _merge_missing_tree(Path(entry.path), target)
                continue
            if not os.path.lexists(target):
                shutil.copy2(entry.path, target)
        except OSError:
            continue


def _merge_index_theme(index_path, extra_index, root):
    """Add the fallback theme's directory entries to our generated index.theme."""
    try:
        our_text = index_path.read_text(encoding="utf-8", errors="replace")
        extra_text = extra_index.read_text(encoding="utf-8", errors="replace")
    except OSError:
        return
    def parse_dirs(text, key):
        for line in text.splitlines():
            if line.startswith(key + "="):
                return [x for x in line.split("=", 1)[1].strip().split(",") if x]
        return []
    our_dirs = parse_dirs(our_text, "Directories")
    our_scaled = parse_dirs(our_text, "ScaledDirectories")
    known = set(our_dirs) | set(our_scaled)
    added = False
    for key, current in (("Directories", our_dirs), ("ScaledDirectories", our_scaled)):
        for d in parse_dirs(extra_text, key):
            if d not in known and (root / d).is_dir():
                current.append(d)
                known.add(d)
                added = True
    if not added:
        return
    sections = {}
    current_name = None
    current_lines = []
    for line in extra_text.splitlines(True):
        stripped = line.strip()
        if stripped.startswith("[") and stripped.endswith("]"):
            if current_name is not None:
                sections[current_name] = "".join(current_lines)
            current_name = stripped[1:-1]
            current_lines = [line]
        elif current_name is not None:
            current_lines.append(line)
    if current_name is not None:
        sections[current_name] = "".join(current_lines)
    existing_sections = set()
    for line in our_text.splitlines():
        stripped = line.strip()
        if stripped.startswith("[") and stripped.endswith("]"):
            existing_sections.add(stripped[1:-1])
    out = []
    for line in our_text.splitlines(True):
        if line.startswith("Directories="):
            out.append("Directories=" + ",".join(our_dirs) + "\n")
        elif line.startswith("ScaledDirectories="):
            out.append("ScaledDirectories=" + ",".join(our_scaled) + "\n")
        else:
            out.append(line)
    if not any(line.startswith("ScaledDirectories=") for line in our_text.splitlines()):
        # Insert after Directories if we have scaled dirs from fallback.
        if our_scaled:
            out.append("ScaledDirectories=" + ",".join(our_scaled) + "\n")
    for d in our_dirs + our_scaled:
        if d in sections and d not in existing_sections:
            out.append("\n" + sections[d])
    index_path.write_text("".join(out), encoding="utf-8")


def _add_mono_aliases(root):
    """Add tray icon aliases that apps request from their own IconThemePath.

    Steam's StatusNotifierItem asks for ``steam_tray_mono`` from
    ~/.local/share/Steam/public (a pale-gray PNG that vanishes on light
    panels). Providing the name in the active theme makes KIconLoader resolve
    it from our recoloured steam.svg instead of Steam's PNG.
    """
    root = Path(root)
    for dirpath, dirnames, filenames in os.walk(root, followlinks=False):
        dirnames[:] = [d for d in dirnames if not os.path.islink(os.path.join(dirpath, d))]
        if "steam.svg" not in filenames:
            continue
        alias = Path(dirpath) / "steam_tray_mono.svg"
        if os.path.lexists(alias):
            continue
        try:
            os.symlink("steam.svg", alias)
        except OSError:
            pass


def _mono_svg(data, color_hex):
    data = COLOR_CLASS_RE.sub(KLASS_ICON_CLASS, data)
    replacement = b"#"+color_hex
    # KIconLoader only resolves ColorScheme-* classes; a custom class is not
    # understood by its SVG engine (currentColor then renders black), so bake
    # the final colour into every currentColor use as well.
    data = data.replace(b"currentColor", replacement)
    data = KLASS_ICON_COLOR_RE.sub(lambda m: m.group(1) + replacement, data)
    return data


def _mono_theme_id(source_marker, color_hex):
    signature = "%s:%s:%s:%s:%s" % (
        source_marker.get("version"), source_marker.get("source"),
        source_marker.get("index_mtime_ns"), source_marker.get("index_size"),
        color_hex.decode("ascii") if isinstance(color_hex, bytes) else color_hex)
    return KLASS_MONO_NAME + "-" + hashlib.sha1(signature.encode("utf-8")).hexdigest()[:8]


def _mono_existing():
    """Return [(dir, marker dict)] for previously generated Klass-Mono dirs."""
    base = xdg_data() / "icons"
    found = []
    try:
        candidates = sorted(base.glob(KLASS_MONO_NAME + "*"))
    except OSError:
        candidates = []
    for path in candidates:
        marker_path = path / KLASS_MONO_MARKER
        if not path.is_dir() or not marker_path.is_file():
            continue
        try:
            marker = json.loads(marker_path.read_text(encoding="utf-8"))
        except (OSError, ValueError):
            continue
        found.append((path, marker))
    return found


def _cleanup_mono_dirs(preserve=None):
    preserve = os.path.abspath(str(preserve)) if preserve is not None else None
    for path, _marker in _mono_existing():
        if preserve is not None and os.path.abspath(str(path)) == preserve:
            continue
        try:
            shutil.rmtree(path)
        except OSError:
            pass


class _MonoBuildCancelled(Exception):
    pass


def _mono_color_hex(marker):
    if not isinstance(marker, dict):
        return None
    rgb = parse_color(marker.get("icon_color"))
    if rgb is None:
        return None
    return ("%02x%02x%02x" % tuple(rgb[:3])).encode("ascii")


def _mono_variant_ready(dest, source_marker):
    try:
        if not (dest / "index.theme").is_file() or not (dest / KLASS_MONO_MARKER).is_file():
            return False
        marker = json.loads((dest / KLASS_MONO_MARKER).read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return False
    return marker == source_marker


def _pick_mono_template(existing, source_marker, skip=None):
    """Find a cached variant with the same source to hardlink unchanged files."""
    skip_abs = os.path.abspath(str(skip)) if skip is not None else None
    for path, marker in existing:
        if skip_abs is not None and os.path.abspath(str(path)) == skip_abs:
            continue
        if not isinstance(marker, dict):
            continue
        if marker.get("version") != KLASS_MONO_VERSION:
            continue
        if marker.get("source") != source_marker.get("source"):
            continue
        if marker.get("index_mtime_ns") != source_marker.get("index_mtime_ns"):
            continue
        if marker.get("index_size") != source_marker.get("index_size"):
            continue
        if _mono_color_hex(marker) is None:
            continue
        try:
            if (path / "index.theme").is_file() and (path / KLASS_MONO_MARKER).is_file():
                return path, marker
        except OSError:
            continue
    return None


def _build_mono_from_template(template_dir, template_marker, tmp, color_hex, check=None):
    """Clone a cached variant using hardlinks and rewrite only colour-bearing SVGs.

    Existing cached variants keep their own inodes; writing the new SVG content
    into tmp never changes the active theme while a switch is in progress.
    """
    old_hex = _mono_color_hex(template_marker)
    if old_hex is None:
        raise OSError("invalid Klass Mono template marker")
    template_dir = Path(template_dir)
    tmp.mkdir(parents=True, exist_ok=False)
    for dirpath, dirnames, filenames in os.walk(template_dir, followlinks=False):
        rel = os.path.relpath(dirpath, template_dir)
        out_dir = tmp if rel == "." else tmp / rel
        out_dir.mkdir(parents=True, exist_ok=True)
        for dname in list(dirnames):
            src = Path(dirpath) / dname
            if src.is_symlink():
                dst = out_dir / dname
                if not os.path.lexists(dst):
                    os.symlink(os.readlink(src), dst)
                dirnames.remove(dname)
        for name in filenames:
            if check is not None:
                check()
            src = Path(dirpath) / name
            dst = out_dir / name
            if name in (KLASS_MONO_MARKER, "icon-theme.cache"):
                continue
            if name == "index.theme":
                # Copy metadata into a private inode; hardlinking it would let
                # the later metadata rewrite mutate cached/sibling variants.
                shutil.copy2(src, dst)
                continue
            if src.is_symlink():
                if not os.path.lexists(dst):
                    os.symlink(os.readlink(src), dst)
                continue
            if not src.is_file():
                continue
            if name.endswith(".svg"):
                data = src.read_bytes()
                updated = KLASS_ICON_COLOR_RE.sub(
                    lambda m: m.group(1) + b"#" + color_hex, data)
                if old_hex and old_hex != color_hex:
                    updated = updated.replace(b"#" + old_hex, b"#" + color_hex)
                if updated != data:
                    dst.write_bytes(updated)
                    continue
            try:
                os.link(src, dst)
            except OSError:
                shutil.copy2(src, dst)


def _build_mono_from_source(source_root, tmp, installed, color_hex, warnings, check=None):
    shutil.copytree(source_root, tmp, symlinks=True,
                    ignore=shutil.ignore_patterns("icon-theme.cache", KLASS_MONO_MARKER))
    fallback_name, fallback_root = _mono_fallback_source(installed)
    if fallback_root is not None and fallback_root.is_dir():
        _merge_missing_tree(fallback_root, tmp)
        _merge_index_theme(tmp / "index.theme", fallback_root / "index.theme", tmp)
    _add_mono_aliases(tmp)
    for dirpath, dirnames, filenames in os.walk(tmp, followlinks=False):
        dirnames[:] = [d for d in dirnames if not os.path.islink(os.path.join(dirpath, d))]
        for name in filenames:
            if check is not None:
                check()
            if not name.endswith(".svg"):
                continue
            path = Path(dirpath) / name
            if path.is_symlink() or not path.is_file():
                continue
            try:
                data = path.read_bytes()
            except OSError:
                continue
            if b"ColorScheme-" not in data and b"Klass-Accent" not in data:
                continue
            updated = _mono_svg(data, color_hex)
            if updated != data:
                try:
                    path.write_bytes(updated)
                except OSError as exc:
                    warnings.append("Klass Mono: cannot write %s: %s" % (path, exc))


def _write_mono_metadata(tmp, source_marker):
    index_path = tmp / "index.theme"
    try:
        lines = index_path.read_text(encoding="utf-8", errors="replace").splitlines(True)
        out = []
        saw_follows = False
        for line in lines:
            if line.startswith("Name="):
                out.append("Name=Klass Mono\n")
            elif line.startswith("Comment="):
                out.append("Comment=Monochrome icons recoloured to the Klass accent colour\n")
            else:
                if line.startswith("FollowsColorScheme="):
                    saw_follows = True
                    out.append("FollowsColorScheme=true\n")
                else:
                    out.append(line)
        if not saw_follows:
            out.append("FollowsColorScheme=true\n")
        _atomic_write_text(index_path, "".join(out))
    except OSError:
        pass
    try:
        _atomic_write_text(tmp / KLASS_MONO_MARKER,
                           json.dumps(source_marker, indent=2, sort_keys=True) + "\n")
    except OSError:
        pass


def _build_mono_variant_tmp(dest, source_root, source_marker, color_hex,
                            installed, existing, warnings, cancel_check=None):
    dest.parent.mkdir(parents=True, exist_ok=True)
    tmp = dest.with_name(".%s.%d.%s.tmp" % (dest.name, os.getpid(), os.urandom(3).hex()))
    if tmp.exists():
        shutil.rmtree(tmp, ignore_errors=True)
    counter = 0

    def check():
        nonlocal counter
        counter += 1
        if cancel_check is not None and (counter % 128) == 0 and cancel_check():
            raise _MonoBuildCancelled()

    try:
        template = _pick_mono_template(existing, source_marker, skip=dest)
        if template is not None:
            _build_mono_from_template(template[0], template[1], tmp, color_hex, check=check)
        else:
            _build_mono_from_source(source_root, tmp, installed, color_hex, warnings, check=check)
        check()
        _write_mono_metadata(tmp, source_marker)
        return tmp
    except _MonoBuildCancelled:
        shutil.rmtree(tmp, ignore_errors=True)
        return None
    except OSError as exc:
        warnings.append("Klass Mono: %s" % exc)
        shutil.rmtree(tmp, ignore_errors=True)
        return None


def ensure_klass_mono(installed, warnings, icon_color):
    """Create/reuse a cached versioned Klass-Mono-<hash> theme.

    The derived theme keeps the source's geometry and symlink layout, fills
    missing system icons from Breeze, and bakes a readable, hue-preserving
    accent (mono_icon_color) into its SVG glyphs. Its directory name changes
    with the icon colour/source so setting [Icons] Theme to the new id makes
    running Plasma/Qt apps reload their cached icon pixmaps.

    Previously generated colour variants are kept as a cache.  Switching back
    to an existing variant is instant and never removes/rewrites the currently
    active theme, so running apps never see an icon theme disappear and KWin
    does not stall on thousands of file writes for every mode switch.
    """
    source_name, source_root = _mono_source(installed)
    color_hex = ("%02x%02x%02x" % tuple(icon_color[:3])).encode("ascii")
    source_marker = (_mono_marker(source_name, source_root, icon_color)
                     if source_root is not None else None)
    existing = _mono_existing()
    if source_root is None:
        for path, _marker in existing:
            if (path / "index.theme").is_file():
                return False, str(path)
        return False, None
    theme_id = _mono_theme_id(source_marker, color_hex)
    dest = xdg_data() / "icons" / theme_id
    if _mono_variant_ready(dest, source_marker):
        return False, str(dest)
    tmp = _build_mono_variant_tmp(
        dest, Path(source_root), source_marker, color_hex,
        installed, existing, warnings,
    )
    if tmp is None:
        for path, _marker in existing:
            if (path / "index.theme").is_file():
                return False, str(path)
        return False, None
    try:
        if dest.exists():
            shutil.rmtree(dest, ignore_errors=True)
        os.replace(tmp, dest)
        tmp = None
        return True, str(dest)
    except OSError as exc:
        warnings.append("Klass Mono: %s" % exc)
        return False, str(dest) if (dest / KLASS_MONO_MARKER).is_file() else None
    finally:
        if tmp is not None and tmp.exists():
            shutil.rmtree(tmp, ignore_errors=True)

def _atomic_symlink(target, path):
    path = Path(path)
    tmp = path.with_name(".%s.%d.%s.tmp" % (path.name, os.getpid(), os.urandom(3).hex()))
    try:
        os.symlink(target, tmp)
        os.replace(tmp, path)
        tmp = None
    finally:
        if tmp is not None:
            try:
                tmp.unlink()
            except OSError:
                pass


def _places_dirs(pack_root):
    """Yield real places directories, skipping directory symlinks (96/128 alias)."""
    pack_root = Path(pack_root)
    for dirpath, dirnames, _files in os.walk(pack_root, followlinks=False):
        # Never descend through symlinked directories.
        dirnames[:] = [d for d in dirnames if not os.path.islink(os.path.join(dirpath, d))]
        if os.path.basename(dirpath) == "places":
            yield Path(dirpath)


def _icon_roots():
    roots = [xdg_data() / "icons"]
    for raw in os.environ.get("XDG_DATA_DIRS", "/usr/local/share:/usr/share").split(":"):
        if raw:
            roots.append(Path(raw) / "icons")
    return [Path(root).resolve(strict=False) for root in roots]


def _safe_pack_dir(entry, warnings, label="Papirus"):
    raw = entry.get("dir") if isinstance(entry, dict) else None
    if not isinstance(raw, str) or not raw:
        warnings.append("%s state: missing pack directory" % label)
        return None
    try:
        candidate = Path(raw).resolve(strict=False)
    except OSError:
        return None
    if candidate.name not in PAPIRUS_THEMES:
        warnings.append("%s state: unknown pack directory %s" % (label, candidate))
        return None
    if not any(candidate != root and candidate.is_relative_to(root) for root in _icon_roots()):
        warnings.append("%s state: pack directory escapes icon roots: %s" % (label, candidate))
        return None
    return candidate


def _safe_relative_entry(root, rel, allow_final_symlink=False):
    if not isinstance(rel, str) or not rel or "\\" in rel:
        return None
    parts = rel.split("/")
    if any(part in ("", ".", "..") for part in parts):
        return None
    root_res = Path(root).resolve(strict=False)
    target = root_res.joinpath(*parts)
    try:
        resolved = target.resolve(strict=False)
    except OSError:
        return None
    if resolved == root_res or not resolved.is_relative_to(root_res):
        return None
    current = root_res
    for part in parts[:-1]:
        current = current / part
        try:
            if current.is_symlink():
                return None
        except OSError:
            return None
    if not allow_final_symlink:
        try:
            if target.is_symlink():
                return None
        except OSError:
            return None
    return target


def apply_papirus(accent, notify, existing_state, warnings):
    """Recolour installed Papirus packs and return their new state entries."""
    old_packs = existing_state.get("papirus") if isinstance(existing_state.get("papirus"), dict) else {}
    new_packs = {}
    installed = installed_icon_themes()
    changed_any = False
    handled_roots = set()

    for pack_name in PAPIRUS_THEMES:
        pack_root = installed.get(pack_name)
        if pack_root is None:
            # Keep a manifest for a pack that vanished only if it still needs restoring.
            if pack_name in old_packs:
                new_packs[pack_name] = old_packs[pack_name]
            continue
        pack_root = Path(pack_root)
        handled_roots.add(pack_name)
        old_entry = old_packs.get(pack_name, {})
        if not isinstance(old_entry, dict):
            old_entry = {}
        old_links = old_entry.get("links", {}) if isinstance(old_entry.get("links"), dict) else {}
        old_generated = ({item for item in old_entry.get("generated", [])
                          if isinstance(item, str)}
                         if isinstance(old_entry.get("generated"), list) else set())
        links = {}
        generated = set()

        for places in _places_dirs(pack_root):
            try:
                names = sorted(os.listdir(places))
            except OSError as exc:
                warnings.append("Papirus %s: %s" % (pack_name, exc))
                continue
            for name in names:
                link_path = places / name
                if not os.path.islink(link_path):
                    continue
                try:
                    target = os.readlink(link_path)
                except OSError:
                    continue
                if "/" in target:
                    continue
                generated_original = _original_from_generated(target)
                if not generated_original and not BLUE_FOLDER_TARGET_RE.match(target):
                    continue
                rel_link = os.path.relpath(str(link_path), str(pack_root)).replace(os.sep, "/")

                # Preserve the original target across repeated applies; if the
                # link was manually changed, adopt the current target.
                old_orig = old_links.get(rel_link)
                if old_orig and target == _generated_name(old_orig):
                    orig_target = old_orig
                elif generated_original:
                    orig_target = generated_original
                else:
                    orig_target = target

                gen_name = _generated_name(orig_target)
                if not gen_name:
                    continue
                source = places / orig_target
                if not source.is_file():
                    # Missing source: don't create a broken link.
                    continue
                try:
                    source_text = source.read_text(encoding="utf-8")
                except (OSError, UnicodeDecodeError) as exc:
                    warnings.append("Papirus %s: cannot read %s: %s" % (pack_name, source, exc))
                    continue
                wanted_svg = _recolor_svg(source_text, accent)
                gen_path = places / gen_name
                rel_gen = os.path.relpath(str(gen_path), str(pack_root)).replace(os.sep, "/")
                try:
                    current_svg = gen_path.read_text(encoding="utf-8") if gen_path.is_file() else None
                except (OSError, UnicodeDecodeError):
                    current_svg = None
                if current_svg != wanted_svg:
                    mode = None
                    try:
                        mode = source.stat().st_mode & 0o777
                    except OSError:
                        mode = 0o644
                    try:
                        _atomic_write_text(gen_path, wanted_svg, mode)
                    except OSError as exc:
                        warnings.append("Papirus %s: cannot write %s: %s" % (pack_name, gen_path, exc))
                        continue
                    changed_any = True
                generated.add(rel_gen)
                links[rel_link] = orig_target

                if target != gen_name:
                    try:
                        _atomic_symlink(gen_name, link_path)
                        changed_any = True
                    except OSError as exc:
                        warnings.append("Papirus %s: cannot relink %s: %s" % (pack_name, link_path, exc))

        # Remove stale generated files from a previous apply that are no longer used.
        active_generated_basenames = {os.path.basename(rel) for rel in generated}
        for rel_gen in sorted(old_generated - generated):
            gen_path = _safe_relative_entry(pack_root, rel_gen)
            if gen_path is None:
                continue
            if gen_path.is_file() and not gen_path.is_symlink() and os.path.basename(rel_gen) not in active_generated_basenames:
                try:
                    gen_path.unlink()
                    changed_any = True
                except OSError:
                    pass

        if links:
            new_packs[pack_name] = {
                "dir": str(pack_root),
                "links": dict(sorted(links.items())),
                "generated": sorted(generated),
            }
        elif old_entry:
            # Nothing is managed now; clean up old manifest entries.
            _restore_pack_entry(old_entry, warnings)
            changed_any = True

    # Keep uninstalled packs that were managed before (for later restore).
    for pack_name, entry in old_packs.items():
        if pack_name not in handled_roots and pack_name in new_packs:
            continue
        if pack_name not in new_packs and pack_name not in PAPIRUS_THEMES:
            new_packs[pack_name] = entry
    return new_packs, changed_any


def _restore_pack_entry(entry, warnings):
    changed = False
    pack_dir = _safe_pack_dir(entry, warnings, label="Papirus restore")
    if pack_dir is None:
        return False
    links = entry.get("links", {}) if isinstance(entry.get("links"), dict) else {}
    for rel_link, original in sorted(links.items()):
        path = _safe_relative_entry(pack_dir, rel_link, allow_final_symlink=True)
        if path is None:
            warnings.append("Papirus restore: unsafe link path %r" % (rel_link,))
            continue
        if (not isinstance(original, str) or not original or original in (".", "..")
                or "/" in original or "\\" in original):
            warnings.append("Papirus restore %s: unsafe link target %r" % (path, original))
            continue
        if not os.path.islink(path):
            continue
        try:
            current = os.readlink(path)
        except OSError:
            continue
        expected_generated = _generated_name(original)
        if current == expected_generated or _original_from_generated(current):
            if current != original:
                try:
                    _atomic_symlink(original, path)
                    changed = True
                except OSError as exc:
                    warnings.append("Papirus restore %s: %s" % (path, exc))
        # A link the user changed by hand is left alone.
    generated = entry.get("generated", []) if isinstance(entry.get("generated"), list) else []
    for rel_gen in generated:
        path = _safe_relative_entry(pack_dir, rel_gen)
        if path is None:
            warnings.append("Papirus restore: unsafe generated path %r" % (rel_gen,))
            continue
        if not path.is_file() or path.is_symlink():
            continue
        # Keep the generated file if a remaining symlink in its directory uses it.
        in_use = False
        try:
            for name in os.listdir(path.parent):
                candidate = path.parent / name
                if os.path.islink(candidate):
                    try:
                        if os.readlink(candidate) == path.name:
                            in_use = True
                            break
                    except OSError:
                        pass
        except OSError:
            pass
        if not in_use:
            try:
                path.unlink()
                changed = True
            except OSError as exc:
                warnings.append("Papirus restore %s: %s" % (path, exc))
    return changed


# ---------------------------------------------------------------------------
# cache / live notifications


def restart_plasma_shell():
    """Ask every running KIconLoader to drop cached icon pixmaps.

    KIconLoader listens on the session bus for
    org.kde.KIconLoader.iconChanged(int) at /KIconLoader and refreshes its
    caches (including Kirigami.Icon and Plasma's StatusNotifier icons). This is
    the same signal KDE's own icon-theme changes emit, so it updates the tray
    live without restarting or bouncing plasmashell/Plasma style.
    """
    sender = shutil.which("dbus-send")
    if sender:
        for group in range(0, 6):
            try:
                subprocess.run(
                    [sender, "--session", "--type=signal", "/KIconLoader",
                     "org.kde.KIconLoader.iconChanged", "int32:%d" % group],
                    stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                    timeout=5, check=False)
            except (OSError, subprocess.SubprocessError):
                pass
        return
    gdbus = shutil.which("gdbus")
    if gdbus:
        for group in range(0, 6):
            try:
                subprocess.run(
                    [gdbus, "emit", "--session", "--object-path", "/KIconLoader",
                     "--signal", "org.kde.KIconLoader.iconChanged", str(group)],
                    stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                    timeout=5, check=False)
            except (OSError, subprocess.SubprocessError):
                pass


def notify_icon_caches(dirs=None):
    kbuild = shutil.which("kbuildsycoca6") or shutil.which("kbuildsycoca5")
    if kbuild:
        try:
            subprocess.run([kbuild, "--noincremental"], stdout=subprocess.DEVNULL,
                           stderr=subprocess.DEVNULL, timeout=30, check=False)
        except (OSError, subprocess.SubprocessError):
            pass
    gtk_cache = shutil.which("gtk-update-icon-cache")
    if gtk_cache:
        for directory in dirs or ():
            directory = Path(directory)
            # Only refresh caches that already exist; don't create new untracked files.
            if (directory / "icon-theme.cache").exists():
                try:
                    subprocess.run([gtk_cache, "-q", "-t", str(directory)],
                                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                                   timeout=20, check=False)
                except (OSError, subprocess.SubprocessError):
                    pass


# ---------------------------------------------------------------------------
# apply / restore API


def _apply_accent_entry(config_path, entry, accent, notify=True):
    """Write AccentColor and record the original value for restore."""
    current_accent, had_accent = ini_read_key(config_path, "General", "AccentColor")
    new_accent = fmt_rgb(accent)
    old_accent_state = entry.get("accent")
    if (isinstance(old_accent_state, dict)
            and old_accent_state.get("applied") == current_accent):
        accent_orig_had = bool(old_accent_state.get("had_key"))
        accent_orig_value = old_accent_state.get("value")
    else:
        accent_orig_had = had_accent
        accent_orig_value = current_accent
    accent_changed = kconfig_write(config_path, "General", "AccentColor",
                                   new_accent, notify=notify)
    entry["accent"] = {
        "had_key": accent_orig_had,
        "value": accent_orig_value,
        "applied": new_accent,
    }
    return entry, accent_changed


def sync_accent(active=None, inactive=None, lightness=None, mode="dark",
                kde_config=None, state_path=None, notify=True):
    """Write the mode's AccentColor before the colour scheme is applied.

    KDE blends the active scheme's selection/highlight roles using the current
    AccentColor.  Updating it only after plasma-apply-colorscheme leaves those
    roles one mode behind, so klass calls this first.  State tracking is kept
    identical to apply() so --restore still returns the original accent.
    """
    mode = "light" if str(mode).lower() == "light" else "dark"
    active_rgb = parse_color(active, parse_color(inactive, (76, 91, 91)))
    inactive_rgb = parse_color(inactive, active_rgb)
    accent = derive_accent(active_rgb, inactive_rgb, lightness=lightness, mode=mode)
    config_path = _abs_path(kde_config if kde_config else default_kde_config())
    state_path = _abs_path(state_path if state_path else default_state_path())
    with state_lock(state_path):
        state = load_state(state_path)
        config_key = str(config_path)
        entry = state["configs"].get(config_key)
        if not isinstance(entry, dict):
            entry = {"file_created": not config_path.exists()}
        else:
            entry.setdefault("file_created", False)
        entry, accent_changed = _apply_accent_entry(config_path, entry, accent, notify=notify)
        state["configs"][config_key] = entry
        if entry == {"file_created": False}:
            state["configs"].pop(config_key, None)
        save_state(state_path, state)
    return {
        "accent": accent,
        "accent_value": fmt_rgb(accent),
        "accent_written": accent_changed,
    }


def prepare_mono_icons(glass="on", active=None, inactive=None, lightness=None,
                       mode="dark", kde_config=None, state_path=None, notify=True):
    """Switch the cached Klass-Mono variant before the colour scheme is applied.

    KDE's colour-scheme notification is also what makes Kirigami/Plasma/KWin
    icon items reload their icons.  If the icon theme is switched afterwards,
    those items keep the previous mode's colour until the next repaint.  Doing
    the cached icon switch first makes the palette update pick up the new
    icons and avoids rewriting anything in the common cached case.
    """
    if isinstance(glass, str):
        glass_on = glass.strip().lower() not in ("off", "false", "0", "no")
    else:
        glass_on = bool(glass)
    active_rgb = parse_color(active, parse_color(inactive, (76, 91, 91)))
    inactive_rgb = parse_color(inactive, active_rgb)
    spec = {
        "active": fmt_rgb(active_rgb),
        "inactive": fmt_rgb(inactive_rgb),
        "glass_on": glass_on,
        "lightness": resolve_lightness(False, lightness, mode),
    }
    icon_color = _klass_mode_icon_color(spec, _load_colorscheme_helper(), _klass_scheme())
    config_path = _abs_path(kde_config if kde_config else default_kde_config())
    state_path = _abs_path(state_path if state_path else default_state_path())
    with mono_icon_lock(), state_lock(state_path):
        state = load_state(state_path)
        config_key = str(config_path)
        entry = state["configs"].get(config_key)
        if not isinstance(entry, dict):
            entry = {"file_created": not config_path.exists()}
        else:
            entry.setdefault("file_created", False)
        current_theme, had_theme = ini_read_key(config_path, "Icons", "Theme")
        if theme_family(current_theme) != "mono":
            return False
        old_icons_state = entry.get("icons")
        if (isinstance(old_icons_state, dict)
                and old_icons_state.get("applied") == current_theme):
            theme_orig_had = bool(old_icons_state.get("had_key"))
            theme_orig_value = old_icons_state.get("value")
        else:
            theme_orig_had = had_theme
            theme_orig_value = current_theme
        installed = installed_icon_themes()
        warnings = []
        mono_changed, mono_dir = ensure_klass_mono(installed, warnings, icon_color)
        if not mono_dir or not (Path(mono_dir) / KLASS_MONO_MARKER).is_file():
            return False
        target_theme = Path(mono_dir).name
        changed = kconfig_write(config_path, "Icons", "Theme", target_theme, notify=notify)
        if not changed and target_theme == current_theme:
            return False
        entry["icons"] = {
            "had_key": theme_orig_had,
            "value": theme_orig_value,
            "applied": target_theme,
        }
        state["mono"] = {"dir": str(mono_dir)}
        state["configs"][config_key] = entry
        save_state(state_path, state)
        if notify:
            restart_plasma_shell()
        return True


def apply(glass=True, active=None, inactive=None, lightness=None, mode="dark",
          icons=True, kde_config=None, state_path=None, notify=True):
    """Apply AccentColor and supported icon-pack integration.

    glass: True/"on"/"off" (accepted for call-site symmetry; accent uses active).
    active/inactive: (r,g,b) or "#RRGGBB"/"r,g,b" strings.
    lightness: 0..100 (>=50 selects light variants/text); mode dark|light fallback.
    Returns a dict summary; raises RuntimeError on a failed accent/theme write.
    """
    if isinstance(glass, str):
        glass_on = glass.strip().lower() not in ("off", "false", "0", "no")
    else:
        glass_on = bool(glass)
    _ = glass_on
    mode = "light" if str(mode).lower() == "light" else "dark"
    active_rgb = parse_color(active, parse_color(inactive, (76, 91, 91)))
    inactive_rgb = parse_color(inactive, active_rgb)
    accent = derive_accent(active_rgb, inactive_rgb, lightness=lightness, mode=mode)
    level = resolve_lightness(False, lightness, mode)
    use_light = level >= 50

    config_path = _abs_path(kde_config if kde_config else default_kde_config())
    state_path = _abs_path(state_path if state_path else default_state_path())
    warnings = []
    summary = {
        "accent": accent,
        "accent_value": fmt_rgb(accent),
        "lightness": level,
        "icons": bool(icons),
        "config": str(config_path),
        "warnings": warnings,
    }

    with mono_icon_lock(), state_lock(state_path):
        state = load_state(state_path)
        config_key = str(config_path)
        entry = state["configs"].get(config_key)
        if not isinstance(entry, dict):
            entry = {"file_created": not config_path.exists()}
        else:
            entry.setdefault("file_created", False)

        # --- AccentColor ---
        entry, accent_changed = _apply_accent_entry(config_path, entry, accent, notify=notify)
        summary["accent_written"] = accent_changed

        # --- selected icon theme variant ---
        current_theme, had_theme = ini_read_key(config_path, "Icons", "Theme")
        family = theme_family(current_theme)
        icon_theme_changed = False
        icon_dirs_changed = set()
        if icons:
            installed = installed_icon_themes()
            old_icons_state = entry.get("icons")
            if family is not None:
                if (isinstance(old_icons_state, dict)
                        and old_icons_state.get("applied") == current_theme):
                    theme_orig_had = bool(old_icons_state.get("had_key"))
                    theme_orig_value = old_icons_state.get("value")
                else:
                    theme_orig_had = had_theme
                    theme_orig_value = current_theme
                mono_changed = False
                mono_dir = None
                if family == "mono":
                    profile = theme_surface_profile(config_path)
                    icon_color = mono_icon_color(accent, profile)
                    mono_changed, mono_dir = ensure_klass_mono(installed, warnings, icon_color)
                    if mono_changed:
                        installed = installed_icon_themes()
                    if mono_dir and (Path(mono_dir) / KLASS_MONO_MARKER).is_file():
                        state["mono"] = {"dir": str(mono_dir)}
                target_theme = preferred_theme(family, use_light, installed)
                if family == "mono" and mono_dir:
                    target_theme = Path(mono_dir).name
                if target_theme:
                    icon_theme_changed = kconfig_write(config_path, "Icons", "Theme",
                                                       target_theme, notify=notify)
                    if icon_theme_changed:
                        icon_dirs_changed.add(str(installed.get(target_theme, "")))
                    if mono_changed and mono_dir:
                        icon_dirs_changed.add(str(mono_dir))
                    entry["icons"] = {
                        "had_key": theme_orig_had,
                        "value": theme_orig_value,
                        "applied": target_theme,
                    }
                    summary["icon_theme"] = target_theme
                else:
                    entry.pop("icons", None)
                    summary["icon_theme"] = current_theme
            else:
                # User selected an unsupported pack (or removed the key):
                # respect it and stop managing the selection.
                entry.pop("icons", None)
                summary["icon_theme"] = current_theme

            # --- Papirus folder recolouring ---
            new_papirus, papirus_changed = apply_papirus(accent, notify, state, warnings)
            state["papirus"] = new_papirus
            summary["papirus_recolored"] = bool(new_papirus)
            summary["papirus_changed"] = bool(papirus_changed)
            if papirus_changed or icon_theme_changed or (family == "mono" and mono_changed):
                for pack_name, pack_entry in new_papirus.items():
                    d = pack_entry.get("dir")
                    if d:
                        icon_dirs_changed.add(d)
                if notify:
                    notify_icon_caches(sorted(d for d in icon_dirs_changed if d))
                    if family == "mono" and (mono_changed or icon_theme_changed):
                        restart_plasma_shell()
        else:
            summary["icon_theme"] = current_theme
            summary["papirus_recolored"] = False
            # --no-icons leaves existing state entries untouched for future restore.

        state["configs"][config_key] = entry
        # Drop empty config entries (unless created tracking is needed? no state if nothing changed).
        if entry == {"file_created": False}:
            state["configs"].pop(config_key, None)
        summary["changed"] = bool(accent_changed or icon_theme_changed
                                  or summary.get("papirus_changed"))
        save_state(state_path, state)
        summary["state"] = str(state_path)
    try:
        repaired = repair_klass_accent_alphas(config_path, notify=notify, sync_icons=False)
        summary["alpha_repaired"] = len(repaired)
    except (RuntimeError, OSError) as exc:
        warnings.append("repair accent alpha: %s" % exc)
        summary["alpha_repaired"] = 0
    return summary


def _restore_config(config_path, entry, notify, warnings):
    changed = False
    # AccentColor
    accent = entry.get("accent") if isinstance(entry.get("accent"), dict) else None
    if accent:
        current, _had = ini_read_key(config_path, "General", "AccentColor")
        applied = accent.get("applied")
        original = accent.get("value")
        original_had = bool(accent.get("had_key"))
        if current == applied:
            if original_had:
                if current != original:
                    changed |= kconfig_write(config_path, "General", "AccentColor",
                                             original, notify=notify)
            else:
                if current is not None:
                    changed |= kconfig_write(config_path, "General", "AccentColor",
                                             None, notify=notify)
        # If current differs from both applied and original, the user changed it
        # after us; leave their choice alone.
    # Icons Theme
    icons = entry.get("icons") if isinstance(entry.get("icons"), dict) else None
    if icons:
        current, _had = ini_read_key(config_path, "Icons", "Theme")
        applied = icons.get("applied")
        original = icons.get("value")
        original_had = bool(icons.get("had_key"))
        if current == applied:
            if original_had:
                if current != original:
                    changed |= kconfig_write(config_path, "Icons", "Theme",
                                             original, notify=notify)
            else:
                if current is not None:
                    changed |= kconfig_write(config_path, "Icons", "Theme",
                                             None, notify=notify)
    # Remove a kdeglobals file that we created and that is now empty.
    if entry.get("file_created") and config_path.exists() and not _ini_has_entries(config_path):
        try:
            config_path.unlink()
            changed = True
        except OSError as exc:
            warnings.append("restore %s: %s" % (config_path, exc))
    return changed


def restore_all(kde_config=None, state_path=None, notify=True):
    """Restore AccentColor, icon theme selection and Papirus changes from state."""
    state_path = _abs_path(state_path if state_path else default_state_path())
    warnings = []
    result = {"accent_restored": False, "icons_restored": False,
              "papirus_restored": False, "warnings": warnings}
    with mono_icon_lock(), state_lock(state_path):
        state = load_state(state_path)
        if state_is_empty(state):
            save_state(state_path, state)
            return result

        configs = state.get("configs", {})
        if not isinstance(configs, dict):
            configs = {}
        config_home_res = xdg_config().resolve(strict=False)
        if kde_config:
            wanted = str(_abs_path(kde_config))
            keys = [wanted] if wanted in configs else []
        else:
            keys = []
            for config_key in list(configs.keys()):
                if not isinstance(config_key, str) or not Path(config_key).is_absolute():
                    warnings.append("restore: unsafe config path %r" % (config_key,))
                    configs.pop(config_key, None)
                    continue
                try:
                    resolved = Path(config_key).resolve(strict=False)
                except OSError:
                    configs.pop(config_key, None)
                    continue
                if resolved == config_home_res or not resolved.is_relative_to(config_home_res):
                    warnings.append("restore: config path escapes config home: %s" % config_key)
                    configs.pop(config_key, None)
                    continue
                keys.append(config_key)
        icon_dirs = set()
        for config_key in keys:
            entry = configs.get(config_key)
            if not isinstance(entry, dict):
                continue
            config_path = _abs_path(config_key)
            changed = _restore_config(config_path, entry, notify, warnings)
            if entry.get("accent"):
                result["accent_restored"] |= changed
            if entry.get("icons"):
                result["icons_restored"] |= changed
            configs.pop(config_key, None)
        if configs:
            state["configs"] = configs
        else:
            state["configs"] = {}

        mono_state = state.pop("mono", None)
        if isinstance(mono_state, dict):
            mono_dir = mono_state.get("dir")
            if isinstance(mono_dir, str) and mono_dir:
                icons_root = (xdg_data() / "icons").resolve(strict=False)
                try:
                    mono_path = Path(mono_dir).resolve(strict=False)
                except OSError:
                    mono_path = None
                if (mono_path is not None
                        and mono_path.name.startswith(KLASS_MONO_NAME + "-")
                        and mono_path.parent == icons_root
                        and mono_path.is_dir() and not mono_path.is_symlink()
                        and (mono_path / KLASS_MONO_MARKER).is_file()):
                    try:
                        shutil.rmtree(mono_path)
                    except OSError as exc:
                        warnings.append("Klass Mono restore %s: %s" % (mono_path, exc))
                else:
                    warnings.append("Klass Mono restore: unsafe directory %r" % (mono_dir,))
        _cleanup_mono_dirs(None)

        papirus_state = state.get("papirus", {})
        if isinstance(papirus_state, dict) and papirus_state:
            for pack_name, pack_entry in list(papirus_state.items()):
                if not isinstance(pack_entry, dict):
                    papirus_state.pop(pack_name, None)
                    continue
                if _restore_pack_entry(pack_entry, warnings):
                    result["papirus_restored"] = True
                    d = pack_entry.get("dir")
                    if d:
                        icon_dirs.add(d)
                papirus_state.pop(pack_name, None)
            if notify and result["papirus_restored"]:
                notify_icon_caches(sorted(icon_dirs))
            if state.get("papirus"):
                state["papirus"] = papirus_state
            else:
                state["papirus"] = {}

        save_state(state_path, state)
    return result


def status(kde_config=None, state_path=None):
    config_path = _abs_path(kde_config if kde_config else default_kde_config())
    state_path = _abs_path(state_path if state_path else default_state_path())
    current_accent, had_accent = ini_read_key(config_path, "General", "AccentColor")
    current_theme, had_theme = ini_read_key(config_path, "Icons", "Theme")
    installed = installed_icon_themes()
    state = load_state(state_path)
    info = {
        "config": str(config_path),
        "state": str(state_path),
        "accent": current_accent if had_accent else None,
        "accent_format_valid": bool(re.match(r"^\d+,\d+,\d+$", current_accent or "")),
        "icon_theme": current_theme if had_theme else None,
        "families": {},
        "state_papirus": sorted((state.get("papirus") or {}).keys())
        if isinstance(state.get("papirus"), dict) else [],
    }
    for family, pack in ICON_PACKS.items():
        variants = {name: name in installed for name in pack["themes"]}
        info["families"][family] = {
            "name": pack["name"],
            "variants": variants,
            "selected_family": theme_family(current_theme) == family if current_theme else False,
            "recolor": pack["recolor"],
        }
    return info


def print_status(info):
    accent = info["accent"] if info["accent"] is not None else "(not set)"
    print("kdeglobals: %s" % info["config"])
    print("AccentColor: %s%s" % (accent, "" if info["accent_format_valid"] or info["accent"] is None else " (unexpected format)"))
    print("Selected icon theme: %s" % (info["icon_theme"] or "(not set)"))
    print("Supported icon packs:")
    for family, pack in info["families"].items():
        variants = ", ".join("%s=%s" % (name, "installed" if ok else "missing")
                             for name, ok in pack["variants"].items())
        extra = ""
        if pack["recolor"] == "papirus":
            extra = " (+ Papirus folder recolouring)"
        elif pack["recolor"] == "mono":
            extra = " (+ generated accent-recoloured Klass-Mono)"
        print("  %s [%s]: %s%s" % (pack["name"], family, variants, extra))
    print("State: %s" % info["state"])
    if info["state_papirus"]:
        print("Managed Papirus packs: %s" % ", ".join(info["state_papirus"]))


# ---------------------------------------------------------------------------
# background prewarming for all modes defined in the klass script


_KLASS_MODE_KEYS = (
    "OUTLINE_COLOR_INACTIVE", "OUTLINE_COLOR_ACTIVE",
    "SHADOW_COLOR_INACTIVE", "SHADOW_COLOR",
    "GLASS_ENABLED", "LIGHT_THEME", "TINT",
)


def _parse_klass_modes(script_path):
    """Read mode colour blocks from the user's klass shell script."""
    text = Path(script_path).read_text(encoding="utf-8", errors="replace")
    values = {}
    order = []
    for line in text.splitlines():
        m = re.match(r'^\s*([A-Z][A-Z0-9_]*)=(?:"([^"]*)"|\'([^\']*)\'|([^\s#]*))', line)
        if not m:
            continue
        name = m.group(1)
        val = next((g for g in m.groups()[1:] if g is not None), "")
        for key in _KLASS_MODE_KEYS:
            suffix = "_" + key
            if not name.endswith(suffix):
                continue
            prefix = name[:-len(suffix)]
            if not prefix or not re.fullmatch(r"[A-Z][A-Z0-9_]*", prefix):
                continue
            if prefix not in values:
                values[prefix] = {}
                order.append(prefix)
            values[prefix][key] = val
            break
    return [(prefix.lower(), values[prefix]) for prefix in order]


def _parse_mode_lightness(text):
    value = str(text or "").strip().lower()
    if value in ("true", "yes", "on"):
        return 100
    if value in ("false", "no", "off", ""):
        return 0
    number = _finite_float(value)
    if number is None:
        return 0
    try:
        return max(0, min(100, int(round(number))))
    except (TypeError, ValueError, OverflowError):
        return 0


def _klass_scheme():
    for path in (xdg_data() / "color-schemes" / "klass.colors",
                 Path("/usr/share/color-schemes/klass.colors")):
        if path.is_file():
            return path
    return None


def _load_colorscheme_helper():
    path = Path(__file__).with_name("theme-colorscheme.py")
    if not path.is_file():
        return None
    try:
        spec = importlib.util.spec_from_file_location("klass_theme_colorscheme", str(path))
        if spec is None or spec.loader is None:
            return None
        module = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(module)
        return module
    except Exception:
        return None


def _klass_mode_icon_color(spec, scheme_helper, klass_path):
    active = parse_color(spec.get("active"), parse_color(spec.get("inactive"), (76, 91, 91)))
    inactive = parse_color(spec.get("inactive"), active)
    accent = derive_accent(active, inactive, lightness=spec.get("lightness"), mode="dark")
    profile = None
    if klass_path is not None:
        if spec.get("glass_on"):
            profile = theme_surface_profile(klass_path)
        elif scheme_helper is not None:
            try:
                with tempfile.TemporaryDirectory(prefix="klass-mono-prewarm-") as tmpdir:
                    out = Path(tmpdir) / "klass-opaque.colors"
                    scheme_helper.generate(str(klass_path), str(out),
                                           active[:3], inactive[:3],
                                           lightness=spec.get("lightness"))
                    if out.is_file():
                        profile = theme_surface_profile(out)
            except Exception:
                profile = None
    return mono_icon_color(accent, profile)


def _lower_prewarm_priority():
    try:
        os.nice(15)
    except (AttributeError, OSError):
        pass
    ionice = shutil.which("ionice")
    if ionice:
        try:
            subprocess.run(
                [ionice, "-c", "3", "-p", str(os.getpid())],
                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                timeout=2, check=False,
            )
        except Exception:
            pass


def prewarm_klass_mono(script_path, wait_idle=True, idle_timeout=30.0):
    """Build cached Klass-Mono variants for all modes in the background.

    This runs with reduced CPU/IO priority and yields immediately if a real
    theme switch is active, so prewarming never competes with KWin or blocks
    the next user action.
    """
    _lower_prewarm_priority()
    try:
        parsed = _parse_klass_modes(script_path)
    except OSError:
        return 0
    if not parsed:
        return 0
    installed = installed_icon_themes()
    source_name, source_root = _mono_source(installed)
    if source_root is None:
        return 0
    scheme_helper = _load_colorscheme_helper()
    klass_path = _klass_scheme()
    missing = []
    seen = set()
    for _mode, vals in parsed:
        active_raw = vals.get("OUTLINE_COLOR_ACTIVE") or vals.get("SHADOW_COLOR") or vals.get("TINT") or ""
        if not active_raw:
            continue
        inactive_raw = (vals.get("OUTLINE_COLOR_INACTIVE")
                        or vals.get("SHADOW_COLOR_INACTIVE")
                        or active_raw)
        glass_raw = vals.get("GLASS_ENABLED", "true")
        glass_on = str(glass_raw).strip().lower() not in ("false", "0", "off", "no")
        spec = {
            "active": active_raw,
            "inactive": inactive_raw,
            "glass_on": glass_on,
            "lightness": _parse_mode_lightness(vals.get("LIGHT_THEME", "")),
        }
        icon_color = _klass_mode_icon_color(spec, scheme_helper, klass_path)
        color_hex = ("%02x%02x%02x" % tuple(icon_color[:3])).encode("ascii")
        source_marker = _mono_marker(source_name, source_root, icon_color)
        theme_id = _mono_theme_id(source_marker, color_hex)
        if theme_id in seen:
            continue
        seen.add(theme_id)
        dest = xdg_data() / "icons" / theme_id
        if not _mono_variant_ready(dest, source_marker):
            missing.append((dest, source_marker, color_hex))
    if not missing:
        return 0
    if wait_idle:
        # Let the switch that launched us acquire the shared transition lock;
        # wait for it to finish instead of competing with the visible update.
        time.sleep(0.4)
        deadline = time.monotonic() + idle_timeout
        while integration_in_progress():
            if time.monotonic() >= deadline:
                return 0
            time.sleep(0.25)
    for dest, source_marker, color_hex in missing:
        if integration_in_progress():
            return 0
        existing = _mono_existing()
        if _mono_variant_ready(dest, source_marker):
            continue
        warnings = []

        def cancelled():
            return integration_in_progress()

        tmp = _build_mono_variant_tmp(
            dest, Path(source_root), source_marker, color_hex,
            installed, existing, warnings, cancel_check=cancelled,
        )
        if tmp is None:
            return 0
        try:
            with mono_icon_lock():
                if integration_in_progress() or _mono_variant_ready(dest, source_marker):
                    return 0
                if dest.exists():
                    shutil.rmtree(dest, ignore_errors=True)
                os.replace(tmp, dest)
                tmp = None
        except OSError:
            return 0
        finally:
            if tmp is not None and tmp.exists():
                shutil.rmtree(tmp, ignore_errors=True)
    return 0


# ---------------------------------------------------------------------------
# CLI


def main(argv=None):
    parser = argparse.ArgumentParser(add_help=True)
    parser.add_argument("--apply", action="store_true", help="apply theme accent/icons (default)")
    parser.add_argument("--restore", action="store_true", help="restore previous accent/icons")
    parser.add_argument("--restore-all", dest="restore_all", action="store_true",
                        help="restore previous accent/icons")
    parser.add_argument("--status", action="store_true", help="show detected accent/icon packs")
    parser.add_argument("--repair", action="store_true",
                        help="repair accent alpha values broken by KDE's Colors accent blend")
    parser.add_argument("--no-sync-icons", action="store_true",
                        help="with --repair: skip the Klass-Mono icon recolour "
                             "(theme-integrate performs it once after the palette is settled)")
    parser.add_argument("--settle", type=float, default=0.0, metavar="SECONDS",
                        help="with --repair: wait until kdeglobals has been unchanged for this long")
    parser.add_argument("--print-accent", action="store_true",
                        help="print the derived accent RGB and exit")
    parser.add_argument("--set-accent", action="store_true",
                        help="write AccentColor + state only (before applying the colour scheme)")
    parser.add_argument("--prepare-icons", action="store_true",
                        help="switch the cached mono icon variant before applying the colour scheme")
    parser.add_argument("--prewarm-script", default=None, metavar="PATH",
                        help="prewarm cached Klass-Mono variants for all modes in a klass script")
    parser.add_argument("--prewarm-no-wait", action="store_true",
                        help="with --prewarm-script: do not wait for active integrations")
    parser.add_argument("--glass", choices=["on", "off"], default="on")
    parser.add_argument("--active", default="")
    parser.add_argument("--inactive", default="")
    parser.add_argument("--lightness", type=float, default=None)
    parser.add_argument("--mode", choices=["dark", "light"], default="dark")
    icon_group = parser.add_mutually_exclusive_group()
    icon_group.add_argument("--icons", dest="icons", action="store_true", default=True)
    icon_group.add_argument("--no-icons", dest="icons", action="store_false")
    parser.add_argument("--kde-config", default=None)
    parser.add_argument("--state", default=None)
    parser.add_argument("--no-notify", action="store_true")
    args = parser.parse_args(argv)
    if args.lightness is not None and not math.isfinite(args.lightness):
        parser.error("--lightness must be a finite number")
    if args.settle is not None and not math.isfinite(args.settle):
        parser.error("--settle must be a finite number")

    try:
        if args.status:
            print_status(status(args.kde_config, args.state))
            return 0
        if args.repair:
            wait_for_config_settle(args.kde_config, args.settle)
            if integration_in_progress():
                # Active integration will repair/sync from the final palette itself.
                return 0
            repair_klass_accent_alphas(args.kde_config, notify=not args.no_notify,
                                        sync_icons=not args.no_sync_icons)
            return 0
        if args.print_accent:
            active = parse_color(args.active, parse_color(args.inactive, (76, 91, 91)))
            inactive = parse_color(args.inactive, active)
            accent = derive_accent(active, inactive, lightness=args.lightness,
                                   mode=args.mode)
            print(fmt_rgb(accent))
            return 0
        if args.set_accent:
            if not (args.active or args.inactive):
                parser.error("--active (or --inactive) is required with --set-accent")
            sync_accent(active=args.active, inactive=args.inactive,
                        lightness=args.lightness, mode=args.mode,
                        kde_config=args.kde_config, state_path=args.state,
                        notify=not args.no_notify)
            return 0
        if args.prepare_icons:
            if not (args.active or args.inactive):
                parser.error("--active (or --inactive) is required with --prepare-icons")
            prepare_mono_icons(glass=args.glass, active=args.active, inactive=args.inactive,
                               lightness=args.lightness, mode=args.mode,
                               kde_config=args.kde_config, state_path=args.state,
                               notify=not args.no_notify)
            return 0
        if args.prewarm_script:
            return prewarm_klass_mono(args.prewarm_script, wait_idle=not args.prewarm_no_wait)
        if args.restore or args.restore_all:
            result = restore_all(kde_config=args.kde_config, state_path=args.state,
                                 notify=not args.no_notify)
            for warning in result["warnings"]:
                print("theme-kde: warning: %s" % warning, file=sys.stderr)
            return 0
        if not (args.active or args.inactive):
            parser.error("--active (or --inactive) is required when applying")
        summary = apply(glass=args.glass, active=args.active, inactive=args.inactive,
                        lightness=args.lightness, mode=args.mode, icons=args.icons,
                        kde_config=args.kde_config, state_path=args.state,
                        notify=not args.no_notify)
        for warning in summary["warnings"]:
            print("theme-kde: warning: %s" % warning, file=sys.stderr)
        return 0
    except (RuntimeError, OSError) as exc:
        print("theme-kde: %s" % exc, file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
