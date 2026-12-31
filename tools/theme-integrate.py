#!/usr/bin/env python3
"""Apply Klass's Glass/opaque integration to the desktop and common applications.

Usage:
    theme-integrate.py --glass on|off [--active R,G,B] [--inactive R,G,B]
                       [--lightness 0..100] [--mode dark|light]
                       [--desktop-theme klass]
    theme-integrate.py --prepare-darkly --glass on|off
    theme-integrate.py --restore-all

When Glass is disabled the transparent Klass surfaces are replaced with the opaque
theme-tinted scheme (done by tools/klass). This helper carries the same switch into the
parts the KDE colour scheme does not cover:

  * Plasma style: keeps the single unified Klass style (klass) installed and synced,
    regenerating its Glass/opaque surfaces and corners from KWin's Rounded Corners
    radius instead of swapping between a separate opaque style and Iridescent-round.
  * KDE accent and icons: writes [General] AccentColor to kdeglobals (for KDE,
    portals and s2udio) and switches supported icon packs (Breeze, Papirus)
    to their light/dark variant, recolouring Papirus folders to the accent.
  * GTK: generates the unified Klass GTK 3 / GTK 4 theme from the palette and
    Glass/opaque state and selects it in gtk settings.
  * Dorkly/Dolphin: sets the Darkly opacity sliders to 100 and adds Dolphin to
    OpaqueApps, then asks running Dorkly applications to reload their configuration.
  * kitty / s2udio: writes a full high-contrast palette block to kitty.conf and the
    quick-access terminal configuration (keeping transparency in Glass mode, and the
    original mid-tone background colour) and writes a matching Klass s2udio theme so
    its text/controls stay readable on the terminal background.
  * Steam / Millennium: writes the live Klass Steam theme state and CSS for the
    Steam Linux Transparency plugin. Glass mode uses the transparent theme; opaque
    mode uses an opaque Klass-palette theme that follows --lightness from 0 (dark)
    to 100 (light).

The original values are kept in $XDG_STATE_HOME/klass/integrations.json and restored by
--glass on or --restore-all.
"""
import argparse
import contextlib
import fcntl
import ctypes
import ctypes.util
from concurrent.futures import ThreadPoolExecutor, as_completed
import hashlib
import importlib.util
import json
import math
import os
import re
import shutil
import stat
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

BEGIN_KITTY = "# BEGIN KLASS GLASS"
END_KITTY = "# END KLASS GLASS"

DARKLY_OPAQUE_KEYS = {
    "MenuOpacity": "100",
    "MenuBarOpacity": "100",
    "ToolBarOpacity": "100",
    "TabBarOpacity": "100",
    "DolphinSidebarOpacity": "100",
    "DolphinViewOpacity": "100",
    "DolphinAltRowOpacity": "100",
    "TransparentDolphinView": "false",
}

# Glass mode uses Dorkly's translucent slider values (the defaults of the
# Klass look: 20% for popup menus, 18% for tab bars and Dolphin panes) so the
# window colour and Glass effect show through. MenuBar/ToolBar/alt-row keys are
# left at their defaults, which already follow the translucent window palette.
DARKLY_GLASS_KEYS = {
    "MenuOpacity": "20",
    "TabBarOpacity": "18",
    "DolphinSidebarOpacity": "18",
    "DolphinViewOpacity": "18",
}
DARKLY_GLASS_RESET_KEYS = (
    "MenuBarOpacity",
    "ToolBarOpacity",
    "DolphinAltRowOpacity",
    "TransparentDolphinView",
)

def home():
    return Path(os.path.expanduser("~"))


def xdg_config():
    return Path(os.environ.get("XDG_CONFIG_HOME") or (home() / ".config"))


def xdg_data():
    return Path(os.environ.get("XDG_DATA_HOME") or (home() / ".local/share"))


def xdg_state():
    return Path(os.environ.get("XDG_STATE_HOME") or (home() / ".local/state"))


_HELPER_MODULES = {}
_HELPER_MODULE_LOCK = threading.Lock()


def helper_module(filename):
    """Load a sibling theme helper script (installed next to this one)."""
    module = _HELPER_MODULES.get(filename)
    if module is not None:
        return module
    with _HELPER_MODULE_LOCK:
        module = _HELPER_MODULES.get(filename)
        if module is not None:
            return module
        candidates = [
            Path(__file__).resolve().parent / filename,
            Path("/usr/share/klass") / filename,
        ]
        for candidate in candidates:
            if not candidate.is_file():
                continue
            name = "klass_" + filename[:-3].replace("-", "_") if filename.endswith(".py") else filename
            spec = importlib.util.spec_from_file_location(name, candidate)
            if spec is None or spec.loader is None:
                continue
            module = importlib.util.module_from_spec(spec)
            try:
                spec.loader.exec_module(module)
            except Exception:
                continue
            _HELPER_MODULES[filename] = module
            return module
    return None


def state_path():
    return xdg_state() / "klass" / "integrations.json"


_STATE_RAW = None


def load_state():
    global _STATE_RAW
    try:
        with open(state_path(), encoding="utf-8") as f:
            raw = f.read()
        data = json.loads(raw)
        if isinstance(data, dict):
            _STATE_RAW = raw
            return data
    except Exception:
        pass
    _STATE_RAW = None
    return {}


def save_state(state):
    global _STATE_RAW
    text = json.dumps(state, indent=2, sort_keys=True) + "\n"
    if text == _STATE_RAW:
        return False
    path = state_path()
    _write_text_atomic(path, text, mode=0o600)
    _STATE_RAW = text
    return True


def parse_rgb(text, fallback=(76, 91, 91)):
    text = str(text or "").strip()
    if not text:
        return fallback
    if text.startswith("#"):
        h = text.lstrip("#")
        if len(h) == 8:  # Klass tints are #AARRGGBB
            h = h[2:]
        if len(h) == 6:
            try:
                return (int(h[0:2], 16), int(h[2:4], 16), int(h[4:6], 16))
            except Exception:
                return fallback
        return fallback
    parts = [p.strip() for p in text.split(",")]
    if len(parts) >= 3:
        try:
            return tuple(max(0, min(255, int(round(float(x))))) for x in parts[:3])
        except Exception:
            return fallback
    return fallback


def clamp_rgb(v):
    return tuple(max(0, min(255, int(round(x)))) for x in list(v)[:3])


def mix(a, b, amount):
    amount = max(0.0, min(1.0, amount))
    return clamp_rgb(a[i] * (1.0 - amount) + b[i] * amount for i in range(3))


def rgb_hex(c):
    r, g, b = clamp_rgb(c)
    return "#%02x%02x%02x" % (r, g, b)


def parse_hex(text):
    if not isinstance(text, str):
        return None
    h = text.strip().lstrip("#")
    if len(h) == 3:
        h = "".join(ch * 2 for ch in h)
    if len(h) != 6:
        return None
    try:
        return (int(h[0:2], 16), int(h[2:4], 16), int(h[4:6], 16))
    except Exception:
        return None


def _design_tokens():
    return helper_module("theme-tokens.py")


def _rgba_css(rgb, alpha):
    return "rgba(%d, %d, %d, %.3f)" % (int(rgb[0]), int(rgb[1]), int(rgb[2]), float(alpha))


def design_steam_css(palette, glass):
    """Klass design CSS layer for the Steam (Millennium) theme.

    The palette provides the opaque ground; glass tint is used for transient
    chrome, inset fields get a hairline and soft inner shadow, controls are
    lit from the pointer, and modal backdrops blur the surface behind them.
    The CSS variables let other Steam mods share the same Klass tokens.
    """
    tm = _design_tokens()
    if tm is None:
        return ""
    dark = relative_luminance(palette["bg"]) < 0.18
    ink = (255, 255, 255) if dark else (20, 22, 24)
    shadow = (0, 0, 0) if dark else (22, 24, 28)
    hairline = _rgba_css(ink, 0.16)
    inner = _rgba_css(shadow, 0.30 if dark else 0.14)
    accent = palette["accent"]
    frost_alpha = tm.FROST_ALPHA if glass == "on" else 1.0
    return f"""

/* ===== Klass design layer (materials, fields, pointer glow, focus blur) ===== */
:root {{
  --klass-pastel-bg: {rgb_hex(palette["bg"])};
  --klass-pastel-surface: {rgb_hex(palette["surface"])};
  --klass-pastel-raised: {rgb_hex(palette["raised"])};
  --klass-well-bg: {rgb_hex(mix(palette["surface"], shadow if dark else ink, tm.WELL_DEPTH))};
  --klass-well-hairline: {hairline};
  --klass-well-inner-shadow: {inner};
  --klass-frost-tint: {_rgba_css(palette["deep"], frost_alpha)};
  --klass-frost-blur: {tm.FROST_BLUR_PX:g}px;
  --klass-frost-filter: blur({tm.FROST_BLUR_PX:g}px) saturate({tm.FROST_SATURATION:g}) brightness({tm.FROST_BRIGHTNESS:g}) contrast({tm.FROST_CONTRAST:g});
  --klass-glaze-radius: {tm.GLAZE_PROXIMITY_RADIUS_PX:g}px;
  --klass-glaze-inner: {_rgba_css(accent, tm.GLAZE_GRADIENT_INNER_ALPHA)};
  --klass-glaze-outer: {_rgba_css(accent, tm.GLAZE_GRADIENT_OUTER_ALPHA)};
  --klass-glaze-fade: {tm.GLAZE_FADE_MS}ms {tm.GLAZE_CSS_EASE};
  --klass-glaze-scale: {tm.GLAZE_SCALE_MS}ms {tm.GLAZE_CSS_SCALE_EASE};
  --klass-veil-blur: {tm.VEIL_BLUR_PX:g}px;
  --klass-veil-saturation: {tm.VEIL_SATURATION:g};
  --klass-veil-radius: {tm.VEIL_RADIUS_PX:g}px;
  --klass-motion-fade: {tm.MOTION_FADE_MS}ms linear;
  --klass-motion-scale: {tm.MOTION_SCALE_MS}ms {tm.MOTION_SCALE_EASE};
}}
input, textarea, select, [role="textbox"] {{
  background-color: var(--klass-well-bg) !important;
  border-color: var(--klass-well-hairline) !important;
  box-shadow: inset 0 1px 2px var(--klass-well-inner-shadow), inset 0 0 0 1px var(--klass-well-inner-shadow) !important;
}}
input:focus, textarea:focus, select:focus {{
  border-color: {rgb_hex(accent)} !important;
  box-shadow: inset 0 0 0 2px {_rgba_css(accent, 0.45)}, inset 0 1px 2px var(--klass-well-inner-shadow) !important;
}}
button, [role="button"], [role="menuitem"], [role="tab"] {{
  transition: background-color var(--klass-glaze-fade), border-color var(--klass-glaze-fade),
              box-shadow var(--klass-glaze-fade), color var(--klass-glaze-fade),
              transform var(--klass-glaze-scale) !important;
}}
button:hover, [role="button"]:hover, [role="menuitem"]:hover {{
  background-image: radial-gradient(var(--klass-glaze-radius) circle at 50% 0%,
    var(--klass-glaze-inner), var(--klass-glaze-outer) 60%, transparent 100%) !important;
  box-shadow: 0 1px 2px {_rgba_css(shadow, 0.24)}, inset 0 1px 0 rgba(255, 255, 255, 0.12) !important;
}}
button:active, [role="button"]:active, button:focus-visible {{
  transform: scale(0.985);
  box-shadow: inset 0 1px 2px var(--klass-well-inner-shadow), 0 0 0 2px {_rgba_css(accent, 0.45)} !important;
}}
dialog::backdrop {{
  backdrop-filter: blur(var(--klass-veil-blur)) saturate({tm.VEIL_SATURATION:g});
  -webkit-backdrop-filter: blur(var(--klass-veil-blur)) saturate({tm.VEIL_SATURATION:g});
}}
"""




def luminance(c):
    return (0.2126 * c[0] + 0.7152 * c[1] + 0.0722 * c[2]) / 255.0


def relative_luminance(c):
    def channel(value):
        value = max(0.0, min(1.0, value / 255.0))
        if value <= 0.03928:
            return value / 12.92
        return ((value + 0.055) / 1.055) ** 2.4

    r, g, b = clamp_rgb(c)
    return 0.2126 * channel(r) + 0.7152 * channel(g) + 0.0722 * channel(b)


def contrast_ratio(a, b):
    la, lb = relative_luminance(a), relative_luminance(b)
    return (max(la, lb) + 0.05) / (min(la, lb) + 0.05)


def darken_for_light(colour, grounds, target=4.8):
    """Darken a foreground until it reaches the target contrast on every light ground."""
    colour = clamp_rgb(colour)
    for _ in range(80):
        if min(contrast_ratio(colour, ground) for ground in grounds) >= target:
            break
        colour = mix(colour, (0, 0, 0), 0.05)
    return colour


LIGHT_BASE_SURFACE = (242, 242, 242)


def tint_light(colour, amount):
    """Mix a mode colour into white for a light, coloured surface."""
    return mix((255, 255, 255), colour, amount)


def resolve_lightness(light=False, lightness=None):
    if lightness is None:
        return 100 if light else 0
    try:
        value = float(lightness)
        if not math.isfinite(value):
            raise ValueError("non-finite lightness")
        return max(0, min(100, int(round(value))))
    except (TypeError, ValueError, OverflowError):
        return 100 if light else 0


LIGHT_ANSI_COLOURS = {
    "color0": "#1f2329",
    "color1": "#b3261e",
    "color2": "#2b6e2f",
    "color3": "#8a6100",
    "color4": "#1f5fa8",
    "color5": "#8a3a9a",
    "color6": "#0f6f78",
    "color7": "#4a5058",
    "color8": "#5c636d",
    "color9": "#d03b32",
    "color10": "#3f8f45",
    "color11": "#a87a00",
    "color12": "#337ac7",
    "color13": "#a655b5",
    "color14": "#26909a",
    "color15": "#2f343a",
}


def read_lines(path):
    try:
        with open(path, encoding="utf-8", errors="surrogateescape") as f:
            return f.read().splitlines(keepends=True)
    except (OSError, UnicodeError):
        return []


def read_text(path):
    try:
        with open(path, encoding="utf-8", errors="surrogateescape") as f:
            return f.read()
    except (OSError, UnicodeError):
        return None


def _atomic_write_bytes(path, data, mode=None, default_mode=0o644):
    target = Path(path).resolve(strict=False)
    target.parent.mkdir(parents=True, exist_ok=True)
    try:
        old_stat = target.stat()
    except OSError:
        old_stat = None
    if mode is None:
        mode = stat.S_IMODE(old_stat.st_mode) if old_stat is not None else default_mode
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
        with os.fdopen(fd, "wb") as f:
            fd_owned = False
            f.write(data)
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


def _write_text_atomic(path, text, mode=None):
    _atomic_write_bytes(path, text.encode("utf-8", "surrogateescape"), mode=mode)


def write_text_if_changed(path, text, old_text=None, original_exists=True):
    if old_text is None:
        old = read_text(path)
    else:
        old = old_text
    if old == text:
        return False
    if not original_exists and not text:
        return False
    _write_text_atomic(path, text)
    return True


def write_if_changed(path, lines, original_exists=True):
    return write_text_if_changed(path, "".join(lines), original_exists=original_exists)


# ---- simple key=value ini editor (keeps the rest of the file intact) ------------------------------


def ini_group_bounds(lines, group):
    start = None
    current = None
    for i, line in enumerate(lines):
        m = re.match(r"^\s*\[(.+?)\]\s*$", line)
        if m:
            if current == group and start is not None:
                return start, i
            current = m.group(1)
            if current == group:
                start = i
    if start is not None:
        return start, len(lines)
    return None, None


def ini_get_lines(lines, group, key):
    start, end = ini_group_bounds(lines, group)
    if start is None:
        return None
    pat = re.compile(r"^\s*" + re.escape(key) + r"\s*=(.*)$")
    for line in lines[start + 1 : end]:
        m = pat.match(line.rstrip("\r\n"))
        if m:
            return m.group(1)
    return None


def ini_set_lines(lines, group, key, value):
    start, end = ini_group_bounds(lines, group)
    if start is None:
        if lines and not lines[-1].endswith("\n"):
            lines[-1] += "\n"
        if lines and lines[-1].strip():
            lines.append("\n")
        lines.append("[%s]\n" % group)
        lines.append("%s=%s\n" % (key, value))
        return
    pat = re.compile(r"^\s*" + re.escape(key) + r"\s*=")
    found = None
    for i in range(start + 1, end):
        if pat.match(lines[i]):
            if found is None:
                found = i
            else:
                lines[i] = "\n" if i == len(lines) - 1 else ""
    if found is None:
        insert_at = end
        while insert_at > start + 1 and not lines[insert_at - 1].strip():
            insert_at -= 1
        lines.insert(insert_at, "%s=%s\n" % (key, value))
    else:
        lines[found] = "%s=%s\n" % (key, value)


def ini_delete_lines(lines, group, key):
    start, end = ini_group_bounds(lines, group)
    if start is None:
        return lines, False
    pat = re.compile(r"^\s*" + re.escape(key) + r"\s*=")
    new_lines = [line for i, line in enumerate(lines) if not (start < i < end and pat.match(line))]
    return new_lines, len(new_lines) != len(lines)


class IniDocument:
    """In-memory key=value document: one read, any edits, at most one atomic write."""

    __slots__ = ("path", "lines", "original")

    def __init__(self, path):
        self.path = path
        self.lines = read_lines(path)
        self.original = "".join(self.lines)

    def get(self, group, key):
        return ini_get_lines(self.lines, group, key)

    def set(self, group, key, value):
        ini_set_lines(self.lines, group, key, value)

    def delete(self, group, key):
        new_lines, removed = ini_delete_lines(self.lines, group, key)
        if removed:
            self.lines = new_lines
        return removed

    def flush(self):
        text = "".join(self.lines)
        if text == self.original:
            return False
        changed = write_text_if_changed(self.path, text, old_text=self.original)
        self.original = text
        return changed


def ini_get(path, group, key):
    return ini_get_lines(read_lines(path), group, key)


def ini_set(path, group, key, value):
    doc = IniDocument(path)
    doc.set(group, key, value)
    return doc.flush()


def ini_delete(path, group, key):
    doc = IniDocument(path)
    doc.delete(group, key)
    return doc.flush()


# ---- Dorkly / Dolphin ------------------------------------------------------------------------


def notify_darkly():
    try:
        subprocess.run(
            ["dbus-send", "--session", "--type=signal", "/DarklyStyle", "org.kde.Darkly.Style.reparseConfiguration"],
            check=False,
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
            timeout=2,
        )
    except Exception:
        pass


def apply_darkly(glass, state):
    cfg = xdg_config() / "darklyrc"
    changed = False
    if glass == "off":
        saved = state.setdefault("darklyrc", {})
        doc = IniDocument(cfg)
        if "values" not in saved:
            saved["values"] = {
                key: doc.get("Style", key) for key in list(DARKLY_OPAQUE_KEYS) + ["OpaqueApps"]
            }
            saved["had_file"] = cfg.exists()
        for key, value in DARKLY_OPAQUE_KEYS.items():
            doc.set("Style", key, value)
        opaque = doc.get("Style", "OpaqueApps") or ""
        apps = [a.strip() for a in opaque.split(",") if a.strip()]
        if "dolphin" not in [a.lower() for a in apps]:
            apps.append("dolphin")
            doc.set("Style", "OpaqueApps", ",".join(apps))
        changed = doc.flush()
        if changed:
            notify_darkly()
    else:
        saved = state.get("darklyrc")
        if saved and "values" in saved:
            doc = IniDocument(cfg)
            for key, value in saved["values"].items():
                if value is None:
                    doc.delete("Style", key)
                else:
                    doc.set("Style", key, value)
            state.pop("darklyrc", None)
            changed = doc.flush()
            if changed:
                notify_darkly()
            if not saved.get("had_file", True):
                try:
                    if cfg.exists() and not any(l.strip() and not l.strip().startswith("[") and l.strip() != "[Style]" for l in doc.lines):
                        cfg.unlink()
                except Exception:
                    pass
        elif cfg.exists():
            # Older/missing integration state must not leave Dolphin in OpaqueApps or
            # the Glass slider values stuck at 100 from an opaque mode.
            doc = IniDocument(cfg)
            for key, value in DARKLY_GLASS_KEYS.items():
                doc.set("Style", key, value)
            for key in DARKLY_GLASS_RESET_KEYS:
                doc.delete("Style", key)
            opaque = doc.get("Style", "OpaqueApps") or ""
            apps = [a.strip() for a in opaque.split(",") if a.strip()]
            filtered = [a for a in apps if a.lower() != "dolphin"]
            if filtered != apps:
                if filtered:
                    doc.set("Style", "OpaqueApps", ",".join(filtered))
                else:
                    doc.delete("Style", "OpaqueApps")
            changed = doc.flush()
            if changed:
                notify_darkly()


# ---- kitty ---------------------------------------------------------------------------------------


_MANAGED_BLOCK_PATTERNS = {}


def _managed_block_pattern(begin, end):
    key = (begin, end)
    pattern = _MANAGED_BLOCK_PATTERNS.get(key)
    if pattern is None:
        pattern = re.compile(
            r"(?ms)^" + re.escape(begin) + r"[^\n]*\n.*?^" + re.escape(end) + r"[^\n]*(?:\n|\Z)"
        )
        _MANAGED_BLOCK_PATTERNS[key] = pattern
    return pattern


def set_managed_block(path, body_lines, begin, end):
    try:
        text = path.read_text(encoding="utf-8", errors="surrogateescape")
        existing_exists = True
    except FileNotFoundError:
        text = ""
        existing_exists = False
    except (OSError, UnicodeError):
        return
    pattern = _managed_block_pattern(begin, end)
    had_block = pattern.search(text) is not None
    stripped = pattern.sub("", text)
    if body_lines is None:
        if had_block and stripped.endswith("\n\n"):
            stripped = stripped[:-1]
        new_text = stripped
    else:
        if stripped and not stripped.endswith("\n"):
            stripped += "\n"
        new_text = stripped + begin + "\n" + "\n".join(body_lines) + "\n" + end + "\n"
    if new_text == text:
        return False
    if not existing_exists and body_lines is None:
        return False
    if body_lines is None and not new_text.strip():
        try:
            path.unlink(missing_ok=True)
        except Exception:
            pass
        return True
    _write_text_atomic(path, new_text)
    return True


def kitty_background(active, light=False, lightness=None):
    amount = resolve_lightness(light, lightness) / 100.0
    dark_bg = mix((10, 11, 12), active, 0.18)
    light_bg = tint_light(active, 0.47)
    return rgb_hex(mix(dark_bg, light_bg, amount))


def apply_kitty(glass, active, inactive=None, state=None, light=False, lightness=None):
    level = resolve_lightness(light, lightness)
    helper = helper_module("theme-kitty.py")
    if helper is not None:
        helper.apply_kitty_integration(
            glass, active, inactive, lightness=level, config_dir=xdg_config() / "kitty"
        )
        return
    cfgdir = xdg_config() / "kitty"
    main_conf = cfgdir / "kitty.conf"
    quick_conf = cfgdir / "quick-access-terminal.conf"
    main_exists = main_conf.exists()
    quick_exists = quick_conf.exists()
    if not main_exists and not quick_exists:
        return
    bg = kitty_background(active, lightness=level)
    block = ["background_opacity 1.0", "background %s" % bg]
    bg_rgb = parse_hex(bg) or LIGHT_BASE_SURFACE
    # As the opaque theme crosses into light surfaces, switch to the readable dark
    # foreground/ANSI palette; the endpoint (100) is the original light theme.
    use_light_palette = relative_luminance(bg_rgb) >= 0.18 and level > 0
    if use_light_palette:
        foreground = rgb_hex(darken_for_light(mix((24, 26, 30), active, 0.04), [bg_rgb], 7.0))
        selection_bg = rgb_hex(tint_light(active, 0.74))
        block.extend([
            "foreground %s" % foreground,
            "cursor %s" % foreground,
            "cursor_text_color %s" % bg,
            "selection_background %s" % selection_bg,
            "selection_foreground %s" % foreground,
        ])
        for key, value in LIGHT_ANSI_COLOURS.items():
            block.append("%s %s" % (key, value))
    block.append("background_blur 0")
    if glass == "off":
        if main_exists:
            set_managed_block(main_conf, block, BEGIN_KITTY, END_KITTY)
        if quick_exists:
            set_managed_block(quick_conf, block, BEGIN_KITTY, END_KITTY)
    else:
        if main_exists:
            set_managed_block(main_conf, None, BEGIN_KITTY, END_KITTY)
        if quick_exists:
            set_managed_block(quick_conf, None, BEGIN_KITTY, END_KITTY)


def restore_kitty_tool():
    helper = helper_module("theme-kitty.py")
    if helper is not None:
        helper.restore_kitty(xdg_config() / "kitty")
    else:
        apply_kitty("on", (0, 0, 0), None)


def apply_kde(glass, active, inactive, light=False, lightness=None, request_token=None):
    if request_token and not transition_request_current(request_token):
        # A newer switch superseded this one before the slow KDE/icon sync;
        # let the newer integration apply its own final state.
        return
    helper = helper_module("theme-kde.py")
    if helper is None:
        return
    level = resolve_lightness(light, lightness)
    try:
        # Re-check under the icon/state lock: an older switch may have waited
        # behind the previous KDE apply and must not write its stale accent over
        # the newer mode's palette.
        with helper.mono_icon_lock():
            if request_token and not transition_request_current(request_token):
                return
            helper.apply(
                glass, active, inactive,
                lightness=level,
                mode="light" if light else "dark",
                icons=True,
            )
    except Exception:
        pass


def apply_gtk(glass, active, inactive, light=False, lightness=None):
    helper = helper_module("theme-gtk.py")
    if helper is None:
        return
    level = resolve_lightness(light, lightness)
    try:
        helper.main([
            "--glass", "on" if glass == "on" else "off",
            "--active", ",".join(str(int(round(x))) for x in active),
            "--inactive", ",".join(str(int(round(x))) for x in inactive),
            "--lightness", str(level),
            "--quiet",
        ])
    except SystemExit:
        pass
    except Exception:
        pass


def restore_gtk_tool():
    helper = helper_module("theme-gtk.py")
    if helper is None:
        return
    try:
        helper.main(["--restore", "--quiet"])
    except SystemExit:
        pass
    except Exception:
        pass


def apply_s2udio_tool(glass, active, inactive, light=False, lightness=None):
    helper = helper_module("theme-kitty.py")
    if helper is None:
        return
    try:
        helper.apply_s2udio(
            active, inactive,
            lightness=resolve_lightness(light, lightness),
            glass=glass,
            config_dir=xdg_config() / "kitty",
        )
    except Exception:
        pass


def restore_kde_tool():
    helper = helper_module("theme-kde.py")
    if helper is not None:
        try:
            helper.restore_all()
        except Exception:
            pass


def restore_s2udio_tool():
    helper = helper_module("theme-kitty.py")
    if helper is not None:
        helper.restore_s2udio()


# ---- Steam / Millennium --------------------------------------------------------------------------


STEAM_THEME_STATE = "steam-theme.json"
STEAM_THEME_CSS = "steam-theme.css"


def steam_theme_template():
    candidates = [
        xdg_data() / "klass" / STEAM_THEME_CSS,
        Path(__file__).resolve().with_name(STEAM_THEME_CSS),
        Path("/usr/share/klass") / STEAM_THEME_CSS,
    ]
    for candidate in candidates:
        try:
            if candidate.is_file():
                return candidate.read_text(encoding="utf-8", errors="surrogateescape")
        except (OSError, UnicodeError):
            continue
    return None


def steam_readable_on_light(colour, target_luminance):
    current = luminance(colour)
    if current <= target_luminance or current <= 0.0:
        return clamp_rgb(colour)
    factor = target_luminance / current
    return clamp_rgb(x * factor for x in colour)


def steam_palette_colors(active, inactive, level):
    """The opaque Steam palette at a 0..100 lightness slider value."""

    def endpoint(light):
        if light:
            bg = mix((255, 255, 255), active, 0.47)
            surface = mix((255, 255, 255), active, 0.42)
            raised = mix((255, 255, 255), active, 0.31)
            border = mix((255, 255, 255), active, 0.70)
            text = mix((24, 26, 30), active, 0.04)
            text_dim = mix((72, 78, 88), active, 0.05)
            accent = mix(active, (16, 18, 22), 0.18)
            accent_hover = mix(accent, (255, 255, 255), 0.10)
            link = steam_readable_on_light(mix(active, (0, 0, 0), 0.30), 0.30)
            link_hover = steam_readable_on_light(mix(link, (0, 0, 0), 0.15), 0.26)
            link_visited = mix(link, (126, 90, 180), 0.30)
            selection_bg = active
            control_bg = mix((255, 255, 255), active, 0.55)
            deep = mix(surface, active, 0.45)
            button_bg = mix(deep, accent, 0.35)
        else:
            bg = mix((35, 35, 35), active, 0.18)
            surface = mix((35, 35, 35), active, 0.26)
            raised = mix((35, 35, 35), active, 0.34)
            border = mix((35, 35, 35), active, 0.46)
            text = mix((242, 242, 238), active, 0.05)
            text_dim = mix((170, 178, 188), active, 0.16)
            accent = active
            accent_hover = mix(active, (255, 255, 255), 0.25)
            link = mix(active, (255, 255, 255), 0.48)
            link_hover = mix(active, (255, 255, 255), 0.72)
            link_visited = mix(link, (196, 170, 232), 0.35)
            selection_bg = mix((35, 35, 35), active, 0.68)
            control_bg = mix((35, 35, 35), active, 0.30)
            deep = mix(surface, active, 0.45)
            button_bg = mix(deep, (10, 12, 16), 0.35)
        selection_fg = ((20, 22, 24)
                        if contrast_ratio((20, 22, 24), selection_bg)
                        >= contrast_ratio((245, 245, 245), selection_bg)
                        else (245, 245, 245))
        return {
            "accent": accent, "accentHover": accent_hover, "inactive": inactive,
            "bg": bg, "surface": surface, "raised": raised, "border": border,
            "text": text, "textDim": text_dim, "link": link, "linkHover": link_hover,
            "linkVisited": link_visited, "selectionBg": selection_bg,
            "selectionFg": selection_fg, "controlBg": control_bg, "deep": deep,
            "buttonBg": button_bg,
        }

    dark = endpoint(False)
    light = endpoint(True)
    if level <= 0:
        out = dark
    elif level >= 100:
        out = light
    else:
        amount = level / 100.0
        out = {key: mix(dark[key], light[key], amount) for key in (
            "accent", "accentHover", "bg", "surface", "raised", "border", "controlBg",
            "deep", "buttonBg")}
        grounds = [out[key] for key in ("bg", "surface", "raised", "controlBg")]
        for key in ("text", "textDim", "link", "linkHover", "linkVisited"):
            def worst(value):
                return min(contrast_ratio(value, ground) for ground in grounds)
            out[key] = dark[key] if worst(dark[key]) >= worst(light[key]) else light[key]
        out["selectionBg"] = mix(dark["selectionBg"], light["selectionBg"], amount)
        out["selectionFg"] = (dark["selectionFg"]
                              if contrast_ratio(dark["selectionFg"], out["selectionBg"])
                              >= contrast_ratio(light["selectionFg"], out["selectionBg"])
                              else light["selectionFg"])
        out["inactive"] = dark["inactive"]
    ink = (20, 22, 24)
    light_ink = (245, 245, 245)
    out["buttonFg"] = (ink
                       if contrast_ratio(ink, out["buttonBg"])
                       >= contrast_ratio(light_ink, out["buttonBg"])
                       else light_ink)
    return out


def steam_opaque_css(template, palette):
    """Turn the glass QuickCSS theme into an opaque theme using the Klass palette."""

    def role_for_rgb(r, g, b):
        if (r, g, b) == (0, 0, 0):
            return palette["bg"]
        # Marker used by the template for selected rows/items.
        if (r, g, b) == (0, 200, 240):
            return palette["selectionBg"]
        # Marker used by the template for deep surfaces (menus, cards).
        if (r, g, b) == (46, 42, 58):
            return palette["deep"]
        # Markers used by the template for compact action buttons and their ink.
        if (r, g, b) == (54, 50, 66):
            return palette["buttonBg"]
        if (r, g, b) == (244, 248, 251):
            return palette["buttonFg"]
        if b > r + 40 and b > g + 40:
            return palette["accent"]
        value = 0.2126 * r + 0.7152 * g + 0.0722 * b
        if value <= 31:
            name = "bg"
        elif value <= 46:
            name = "surface"
        elif value <= 62:
            name = "raised"
        elif value <= 78:
            name = "controlBg"
        else:
            name = "border"
        return palette[name]

    def replace_rgba(match):
        r, g, b = (int(match.group(i)) for i in (1, 2, 3))
        alpha = float(match.group(4))
        role = role_for_rgb(r, g, b)
        if alpha <= 0:
            return "rgba(%d, %d, %d, 0)" % tuple(role)
        return rgb_hex(role)

    css = re.sub(r"rgba\(\s*(\d+)\s*,\s*(\d+)\s*,\s*(\d+)\s*,\s*([0-9.]+)\s*\)", replace_rgba, template)
    css = re.sub(r"(?<![-\w])transparent(?![-\w])", rgb_hex(palette["bg"]), css)
    text = rgb_hex(palette["text"])
    css = css.replace("#dfe3e6", text)
    css = re.sub(r"(?<![-a-zA-Z])color\s*:\s*rgb\([^)]*\)", lambda _m: "color: " + text, css)
    link = rgb_hex(palette["link"])
    link_hover = rgb_hex(palette["linkHover"])
    border = rgb_hex(palette["border"])
    control_bg = rgb_hex(palette["controlBg"])
    surface = rgb_hex(palette["surface"])
    accent = rgb_hex(palette["accent"])
    scheme = "light" if relative_luminance(palette["bg"]) >= 0.18 else "dark"
    selectors = [
        "html.MillenniumWindow_MainSteamWindow",
        "html.MillenniumWindow_Settings",
        "html.MillenniumWindow_FriendsList",
        "html.MillenniumWindow_ContextMenu",
        "html.friendsui-container",
    ]
    roots = ",\n".join(s + " body" for s in selectors)
    # Dark native overlays keep their own light text colors.
    preserve_light = ":not(.vO1QeI3w9Dk-):not(.vO1QeI3w9Dk- *):not(.miniProfileHoverInner):not(.miniProfileHoverInner *)"
    everything = ",\n".join(s + " body *" + preserve_light for s in selectors)
    links = ",\n".join(s + " body a" + preserve_light for s in selectors)
    inputs = ",\n".join(s + " body :where(input, textarea, select)" for s in selectors)
    extra = f"""

/* ===== Klass opaque theme (Steam/Millennium) ===== */
{",\n".join(selectors)} {{
    background-color: {rgb_hex(palette["bg"])} !important;
    color: {text} !important;
    color-scheme: {scheme} !important;
}}
{roots} {{
    background-color: {rgb_hex(palette["bg"])} !important;
    color: {text} !important;
    scrollbar-color: {accent} {surface} !important;
}}
{everything} {{
    color: {text} !important;
}}
{links} {{
    color: {link} !important;
}}
{links.replace(" body a", " body a:hover")} {{
    color: {link_hover} !important;
}}
{inputs} {{
    background-color: {control_bg} !important;
    color: {text} !important;
    border-color: {border} !important;
}}
"""
    return css.rstrip("\n") + extra


def steam_ui_build():
    """The running Steam UI build, whose hashed CSS module classes this theme targets."""
    build_re = re.compile(r"(?:^|\s)-buildid(?:=|\s+)(\d+)")
    try:
        procs = sorted(Path("/proc").iterdir(), key=lambda path: path.name)
    except OSError:
        procs = []
    for proc in procs:
        if not proc.name.isdigit():
            continue
        try:
            raw = (proc / "cmdline").read_bytes()
        except OSError:
            continue
        cmdline = raw.replace(b"\0", b" ").decode("utf-8", "ignore")
        if "steamwebhelper" not in cmdline:
            continue
        match = build_re.search(cmdline)
        if match:
            return match.group(1)
    steam_root = Path.home() / ".local/share/Steam"
    for name in ("content_log.txt", "content_log.previous.txt", "bootstrap_log.txt", "console-linux.txt"):
        try:
            text = (steam_root / "logs" / name).read_text(encoding="utf-8", errors="ignore")
        except OSError:
            continue
        matches = re.findall(r"(?:Client version:\s*|buildid[=:\s]+)(\d{6,})", text)
        if matches:
            return matches[-1]
    return "unknown"


def apply_steam(glass, active, inactive, state, light=False, lightness=None):
    level = resolve_lightness(light, lightness)
    template = steam_theme_template()
    if template is None:
        return
    palette = steam_palette_colors(active, inactive, level)
    build = steam_ui_build()
    css = template if glass == "on" else steam_opaque_css(template, palette)
    css += design_steam_css(palette, glass)
    css = "/* Steam UI build: %s */\n%s" % (build, css)
    state_dir = xdg_state() / "klass"
    state_dir.mkdir(parents=True, exist_ok=True)
    payload = {
        "glass": glass == "on",
        "lightness": level,
        "light": relative_luminance(palette["bg"]) >= 0.18,
        "steamuiBuild": build,
        "palette": {key: rgb_hex(value) for key, value in palette.items()},
    }
    write_text_if_changed(state_dir / STEAM_THEME_STATE,
                          json.dumps(payload, separators=(",", ":"), sort_keys=True) + "\n")
    write_text_if_changed(state_dir / STEAM_THEME_CSS, css)


def remove_steam():
    state_dir = xdg_state() / "klass"
    for name in (STEAM_THEME_STATE, STEAM_THEME_CSS):
        try:
            (state_dir / name).unlink(missing_ok=True)
        except OSError:
            pass


# ---- Plasma style --------------------------------------------------------------------------------


def plasma_current_theme():
    name = ini_get(xdg_config() / "plasmarc", "Theme", "name")
    if name:
        return name.strip()
    try:
        out = subprocess.check_output(
            ["kreadconfig6", "--file", "plasmarc", "--group", "Theme", "--key", "name"],
            stderr=subprocess.DEVNULL,
            text=True,
            timeout=2,
        ).strip()
        return out
    except Exception:
        return ""


def plasma_apply_theme(name):
    if not name:
        return
    try:
        result = subprocess.run(
            ["plasma-apply-desktoptheme", name],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
            timeout=10,
            check=False,
        )
        if result.returncode == 0:
            return
    except Exception:
        pass
    for args in (
        ["kwriteconfig6", "--file", "plasmarc", "--group", "Theme", "--key", "name", name],
        ["kwriteconfig6", "--file", "plasmarc", "--group", "Theme", "--key", "name", name, "--notify"],
    ):
        try:
            subprocess.run(args, check=False, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=3)
            return
        except Exception:
            continue


def plasma_theme_installed(name):
    return bool(name) and (
        (xdg_data() / "plasma" / "desktoptheme" / name).is_dir()
        or (Path("/usr/share/plasma/desktoptheme") / name).is_dir()
    )


def plasma_style_fingerprint(theme_dir):
    digest = hashlib.sha256()
    try:
        files = sorted(p for p in theme_dir.rglob("*") if p.is_file())
    except OSError:
        return ""
    for path in files:
        try:
            rel = path.relative_to(theme_dir).as_posix()
            data = path.read_bytes()
        except OSError:
            continue
        digest.update(rel.encode("utf-8", "surrogateescape"))
        digest.update(b"\0")
        digest.update(data)
        digest.update(b"\0")
    return digest.hexdigest()


THEME_NAME_RE = re.compile(r"^[A-Za-z0-9][A-Za-z0-9._-]{0,127}$")


def valid_theme_name(name):
    return (isinstance(name, str) and bool(THEME_NAME_RE.fullmatch(name))
            and name not in (".", ".."))


def apply_plasma_style(glass, desired, state):
    # One unified Klass style handles Glass and opaque surfaces by regenerating
    # its variants in place; the old separate klass-opaque/Iridescent-round
    # theme swap is retired.
    if desired is not None and not isinstance(desired, str):
        raise ValueError("invalid desktop theme name")
    theme = "klass" if not desired or desired in ("klass-opaque", "Iridescent-round") else desired
    if not valid_theme_name(theme):
        raise ValueError("invalid desktop theme name: %r" % (theme,))
    theme_root = (xdg_data() / "plasma" / "desktoptheme").resolve(strict=False)
    theme_dir = xdg_data() / "plasma" / "desktoptheme" / theme
    resolved_theme_dir = theme_dir.resolve(strict=False)
    if resolved_theme_dir == theme_root or not resolved_theme_dir.is_relative_to(theme_root):
        raise ValueError("desktop theme path escapes desktoptheme root")
    manifest_path = theme_dir / ".klass-theme.json"
    before = read_text(manifest_path)
    before_fp = plasma_style_fingerprint(theme_dir)
    helper = helper_module("theme-desktoptheme.py")
    if helper is not None:
        try:
            helper.main([
                "--sync", "--theme-name", theme,
                "--glass", "on" if glass == "on" else "off",
                "--quiet",
            ])
            resolved_after = theme_dir.resolve(strict=False)
            if (resolved_after == theme_root
                    or not resolved_after.is_relative_to(theme_root)):
                raise ValueError("desktop theme sync escaped desktoptheme root")
            after_manifest_text = read_text(manifest_path)
            if after_manifest_text is not None:
                after_manifest = json.loads(after_manifest_text)
                if isinstance(after_manifest, dict) and after_manifest.get("theme") != theme:
                    raise ValueError("desktop theme manifest does not match requested theme")
        except Exception:
            pass
    # Keep only the unified style in charge; drop the legacy saved swap state.
    state.pop("plasma", None)
    if not plasma_theme_installed(theme):
        return
    after = read_text(manifest_path)
    after_fp = plasma_style_fingerprint(theme_dir)
    changed = before != after or before_fp != after_fp
    current = plasma_current_theme()
    if current != theme:
        plasma_apply_theme(theme)
    elif changed:
        # The plasma-apply tool refuses to re-apply the already active name;
        # bounce through the helper so Plasma/KSvg re-reads the regenerated SVGs
        # instead of keeping stale Glass backgrounds cached in popups/tooltips.
        reloader = getattr(helper, "reload_plasma_theme", None) if helper is not None else None
        if callable(reloader):
            try:
                reloader(theme, theme_dir)
            except Exception:
                plasma_apply_theme(theme)
        else:
            plasma_apply_theme(theme)


# ---- entry point ---------------------------------------------------------------------------------


def lower_background_priority():
    """Keep the background integration from starving the compositor or disk IO."""
    try:
        os.nice(10)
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


def apply_glass(glass, active, inactive, desktop_theme, light=False, lightness=None,
                lock_handle=None, request_token=None):
    state = load_state()
    level = resolve_lightness(light, lightness)
    # Load helper modules on the main thread so the worker threads only call
    # their functions (and each module's import state is settled once).
    for filename in ("theme-kde.py", "theme-kitty.py", "theme-gtk.py",
                     "theme-desktoptheme.py"):
        helper_module(filename)
    # All fast app integrations touch separate files/configs and run together.
    # The KDE/icon sync runs concurrently too, but its slow Klass-Mono pass does
    # not hold the instance lock: once the fast app outputs and state are saved,
    # the lock is released so the next quick switch can apply immediately. A
    # newer request also supersedes the old KDE sync before it starts heavy work.
    jobs = [
        ("darkly", apply_darkly, (glass, state), {}),
        ("kitty", apply_kitty, (glass, active, inactive, state), {"light": light, "lightness": level}),
        ("s2udio", apply_s2udio_tool, (glass, active, inactive), {"light": light, "lightness": level}),
        ("gtk", apply_gtk, (glass, active, inactive), {"light": light, "lightness": level}),
        ("steam", apply_steam, (glass, active, inactive, state), {"lightness": level}),
        ("plasma", apply_plasma_style, (glass, desktop_theme, state), {}),
    ]
    with ThreadPoolExecutor(max_workers=len(jobs) + 1, thread_name_prefix="klass-theme") as pool:
        kde_future = pool.submit(
            apply_kde, glass, active, inactive,
            light=light, lightness=level, request_token=request_token,
        )
        futures = {
            pool.submit(fn, *args, **kwargs): name
            for name, fn, args, kwargs in jobs
        }
        for future in as_completed(futures):
            name = futures[future]
            try:
                future.result()
            except Exception as exc:
                print("theme-integrate: %s: %s" % (name, exc), file=sys.stderr)
        save_state(state)
        if lock_handle is not None:
            try:
                lock_handle.close()
            except Exception:
                pass
        try:
            kde_future.result()
        except Exception as exc:
            print("theme-integrate: kde: %s" % exc, file=sys.stderr)


def restore_all():
    state = load_state()
    apply_darkly("on", state)
    restore_kitty_tool()
    restore_s2udio_tool()
    restore_kde_tool()
    restore_gtk_tool()
    remove_steam()
    apply_plasma_style("on", "klass", state)
    save_state(state)
    try:
        state_path().unlink(missing_ok=True)
        state_path().parent.rmdir()
    except Exception:
        pass


def transition_request_path():
    return state_path().parent / "theme-request"


def write_transition_request(token):
    _write_text_atomic(transition_request_path(), token, mode=0o600)


def transition_request_current(token):
    try:
        return transition_request_path().read_text(encoding="utf-8").strip() == token
    except OSError:
        return False


def acquire_transition_lock():
    """Shared marker held while any integration is active (repair service checks it)."""
    path = state_path().parent / "theme-transition.lock"
    path.parent.mkdir(parents=True, exist_ok=True)
    handle = open(path, "a")
    try:
        fcntl.flock(handle.fileno(), fcntl.LOCK_SH)
    except Exception:
        pass
    return handle


def acquire_instance_lock():
    path = state_path().parent / "integrate.lock"
    path.parent.mkdir(parents=True, exist_ok=True)
    handle = open(path, "a")
    try:
        fcntl.flock(handle.fileno(), fcntl.LOCK_EX)
    except Exception:
        pass
    return handle


def main():
    lower_background_priority()
    token = "%d-%d" % (time.time_ns(), os.getpid())
    write_transition_request(token)
    transition_handle = acquire_transition_lock()
    lock_handle = acquire_instance_lock()
    try:
        parser = argparse.ArgumentParser(add_help=True)
        parser.add_argument("--glass", choices=["on", "off"])
        parser.add_argument("--active", default="")
        parser.add_argument("--inactive", default="")
        parser.add_argument("--desktop-theme", default="klass")
        parser.add_argument("--lightness", type=float, default=None)
        parser.add_argument("--mode", choices=("dark", "light"), default="dark")
        parser.add_argument("--restore-all", action="store_true")
        parser.add_argument("--prepare-darkly", action="store_true",
                            help="only restore/apply the Dorkly (Dolphin) Glass state")
        args = parser.parse_args()
        if not valid_theme_name(args.desktop_theme):
            parser.error("--desktop-theme must be a simple theme name (letters, digits, '.', '_', '-')")
        if args.lightness is not None and not math.isfinite(args.lightness):
            parser.error("--lightness must be a finite number")
        if args.restore_all:
            restore_all()
            return 0
        if not args.glass:
            parser.error("--glass on|off or --restore-all is required")
        if args.prepare_darkly:
            # Klass calls this before switching from klass-opaque to klass so running
            # Dolphin windows drop OpaqueApps / 100% sliders while their palette is still
            # opaque, then become translucent when the Klass scheme arrives.
            state = load_state()
            apply_darkly(args.glass, state)
            save_state(state)
            return 0
        active = parse_rgb(args.active)
        inactive = parse_rgb(args.inactive, active)
        apply_glass(args.glass, active, inactive, args.desktop_theme,
                    light=(args.mode == "light"), lightness=args.lightness,
                    lock_handle=lock_handle, request_token=token)
        return 0
    finally:
        for handle in (lock_handle, transition_handle):
            try:
                handle.close()
            except Exception:
                pass


if __name__ == "__main__":
    sys.exit(main())
