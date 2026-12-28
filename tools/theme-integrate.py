#!/usr/bin/env python3
"""Apply Klass's Glass/opaque integration to the desktop and common applications.

Usage:
    theme-integrate.py --glass on|off [--active R,G,B] [--inactive R,G,B]
                       [--lightness 0..100] [--mode dark|light]
                       [--desktop-theme klass] [--no-restart-yapfast]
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
  * Zen Browser: all Klass Zen changes apply only while the Klass Zen extension is
    installed and enabled in that profile (the extension handles live
    transparency and page theming). When the extension is missing or disabled,
    Klass-managed palette/prefs are removed and Zen settings return to defaults.
  * Yapfast: keeps the Klass custom theme at 80% see-through and a derived opaque
    "Klass Opaque" theme at 0%, selecting Klass Opaque while Glass is off and Klass
    again when it is enabled. Yapfast is not restarted automatically; its layout is updated for its
    next start. --lightness runs from 0 (dark opaque theme) to 100 (light opaque theme);
    values between blend the surfaces and choose readable foregrounds. --mode dark|light
    is still accepted for older callers.
  * Steam / Millennium: writes the live Klass Steam theme state and CSS for the
    Steam Linux Transparency plugin. Glass mode uses the transparent theme; opaque
    mode uses an opaque Klass-palette theme that follows --lightness from 0 (dark)
    to 100 (light).

The original values are kept in $XDG_STATE_HOME/klass/integrations.json and restored by
--glass on or --restore-all.
"""
import argparse
import configparser
import contextlib
import fcntl
import copy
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
import signal
import sqlite3
import stat
import struct
import subprocess
import sys
import tempfile
import threading
import time
import zlib
from pathlib import Path

BEGIN_KITTY = "# BEGIN KLASS GLASS"
END_KITTY = "# END KLASS GLASS"
BEGIN_ZEN = "// BEGIN KLASS GLASS"
END_ZEN = "// END KLASS GLASS"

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

# Both master switches are required by Zen: if either is off, transparency stops
# working after a restart. The Linux-specific switch also takes effect live, so it
# is what Glass-off toggles to make the running browser opaque without a restart.
ZEN_REQUIRED_PREFS = [
    "browser.tabs.allow_transparent_browser",
    "zen.widget.linux.transparency",
]
ZEN_OPTIONAL_PREFS = [
    "mod.sameerasw.zen_transparent_sidebar_enabled",
    "mod.sameerasw.zen_transparent_glance_enabled",
    "theme.better_find_bar.transparent_background",
]
ZEN_TRANSPARENCY_PREFS = ZEN_REQUIRED_PREFS + ZEN_OPTIONAL_PREFS
# Glass-off leaves the general "allow transparent browser" switch alone and only
# disables the Linux-specific option plus the extra opacity options.
ZEN_OFF_PREFS = [key for key in ZEN_TRANSPARENCY_PREFS
                 if key != "browser.tabs.allow_transparent_browser"]

# Only used to create a Klass theme when the user does not have one yet.
DEFAULT_GLASS_TEMPLATE = {
    "see_through": {
        "follow_theme": True,
        "amount": 80,
        "look": "clear",
        "tint": 40,
        "edges": True,
        "grain": True,
        "each_pane": True,
        "backdrop": "acrylic",
    },
    "custom_themes": [
        {
            "id": "custom:1",
            "name": "Klass",
            "base": "yap",
            "dark": True,
            "colours": {
                "accent": "#c0c0c0",
                "accent-hover": "#d6d6d6",
                "accent-soft": "#3a3b40",
                "active": "#2f3037",
                "avatar": "#6b7280",
                "button-default": "#101114",
                "button-default-hover": "#1a1b20",
                "chat": "#1e1f24",
                "danger": "#f0545e",
                "danger-hover": "#f46f77",
                "edge": "#000000",
                "faint": "#6b6b6b",
                "field": "#2a2b32",
                "hover": "#2a2b31",
                "line": "#3a3b42",
                "link": "#64adf6",
                "live": "#3ecf7e",
                "loud": "#ff8c42",
                "muted": "#9a9a9a",
                "on-accent": "#4d4d4d",
                "on-danger": "#ffffff",
                "outline": "#2c2d34",
                "outline-chat": "#2c2d34",
                "outline-field": "#2c2d34",
                "overlay": "#ffffff",
                "panel": "#121316",
                "rail": "#111215",
                "raised": "#26272e",
                "reply-spine": "#8a8a8a",
                "row-hover": "#25262c",
                "secondary": "#c6c6c6",
                "shimmer": "#2e2f36",
                "sidebar": "#17181c",
                "stage": "#1e1f24",
                "sunken": "#0e0f12",
                "text": "#ffffff",
                "tooltip": "#101010",
            },
        }
    ],
}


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


def design_zen_css(palette, glass):
    tm = _design_tokens()
    if tm is None:
        return ""
    dark = relative_luminance(palette["bg"]) < 0.18
    ink = (255, 255, 255) if dark else (20, 22, 24)
    shadow = (0, 0, 0) if dark else (22, 24, 28)
    return """

/* ===== Klass design tokens ===== */
:root {
  --klass-pastel-bg: %s;
  --klass-pastel-surface: %s;
  --klass-well-hairline: %s;
  --klass-well-inner-shadow: %s;
  --klass-frost-tint: %s;
  --klass-frost-blur: %gpx;
  --klass-glaze-radius: %gpx;
  --klass-glaze-fade: %dms linear;
  --klass-glaze-scale: %dms cubic-bezier(0.2, 0, 0, 1);
  --klass-veil-blur: %gpx;
  --klass-veil-saturation: %g;
  --klass-veil-radius: %gpx;
}
""" % (
        rgb_hex(palette["bg"]), rgb_hex(palette["surface"]),
        _rgba_css(ink, 0.16),
        _rgba_css(shadow, 0.30 if dark else 0.14),
        _rgba_css(palette["deep"], tm.FROST_ALPHA if glass == "on" else 1.0),
        tm.FROST_BLUR_PX, tm.GLAZE_PROXIMITY_RADIUS_PX,
        tm.GLAZE_FADE_MS, tm.GLAZE_SCALE_MS,
        tm.VEIL_BLUR_PX, tm.VEIL_SATURATION, tm.VEIL_RADIUS_PX,
    )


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


# Fraction of the mode colour mixed into white for each Yapfast surface. The panel
# matches the KDE Window background; content areas stay lighter while controls and
# borders carry more of the hue, giving a pastel light theme instead of a white one.
LIGHT_YAPFAST_SURFACES = {
    "rail": 0.55,
    "sidebar": 0.51,
    "panel": 0.47,
    "chat": 0.46,
    "stage": 0.46,
    "raised": 0.30,
    "field": 0.28,
    "sunken": 0.55,
    "hover": 0.51,
    "active": 0.57,
    "row-hover": 0.47,
    "line": 0.70,
    "outline": 0.70,
    "outline-chat": 0.70,
    "outline-field": 0.70,
    "edge": 0.78,
    "button-default": 0.49,
    "button-default-hover": 0.55,
    "accent-soft": 0.61,
    "tooltip": 0.31,
    "shimmer": 0.51,
    "reply-spine": 0.64,
    "avatar": 0.54,
}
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


# ---- Zen Browser ---------------------------------------------------------------------------------


def zen_profile_dirs():
    base = xdg_config() / "zen"
    found = []
    ini = base / "profiles.ini"
    if ini.exists():
        parser = configparser.ConfigParser(interpolation=None)
        try:
            parser.read(ini, encoding="utf-8")
            for section in parser.sections():
                if not section.lower().startswith("profile"):
                    continue
                path = parser.get(section, "Path", fallback="").strip()
                if not path:
                    continue
                is_relative = parser.get(section, "IsRelative", fallback="1").strip() != "0"
                profile = base / path if is_relative else Path(path)
                if (profile / "prefs.js").exists() and profile not in found:
                    found.append(profile)
        except Exception:
            pass
    if base.exists():
        for profile in base.glob("*/prefs.js"):
            p = profile.parent
            if p not in found:
                found.append(p)
    return found


def zen_pref_regex(key):
    return re.compile(r'^\s*user_pref\("' + re.escape(key) + r'",\s*(.*)\);\s*$')


def zen_pref_expr(value):
    if isinstance(value, bool):
        return "true" if value else "false"
    return json.dumps(value)


def zen_read_original_lines(lines, key):
    pat = zen_pref_regex(key)
    for line in lines:
        stripped = line.rstrip("\r\n")
        match = pat.match(stripped)
        if match:
            return {"present": True, "line": stripped, "value": match.group(1)}
    return {"present": False, "line": None, "value": "false"}


def zen_read_original(path, key):
    return zen_read_original_lines(read_lines(path), key)


def zen_set_pref_lines(lines, key, expr):
    pat = zen_pref_regex(key)
    new_line = 'user_pref("%s", %s);\n' % (key, expr)
    found = False
    for i, line in enumerate(lines):
        if pat.match(line.rstrip("\r\n")):
            lines[i] = new_line
            found = True
            break
    if not found:
        if lines and not lines[-1].endswith("\n"):
            lines[-1] += "\n"
        lines.append(new_line)
    return lines


def zen_restore_pref_lines(lines, key, meta):
    pat = zen_pref_regex(key)
    if meta.get("present"):
        original = meta.get("line") or ('user_pref("%s", %s);' % (key, meta.get("value", "false")))
        if not original.endswith("\n"):
            original += "\n"
        found = False
        for i, line in enumerate(lines):
            if pat.match(line.rstrip("\r\n")):
                lines[i] = original
                found = True
                break
        if not found:
            lines.append(original)
    else:
        lines = [line for line in lines if not pat.match(line.rstrip("\r\n"))]
    return lines


ZEN_PALETTE_BEGIN = "/* BEGIN KLASS ZEN PALETTE */"
ZEN_PALETTE_END = "/* END KLASS ZEN PALETTE */"
ZEN_PALETTE_STATE = "zen-palette.css"


def zen_palette_css(active, inactive, light=False, lightness=None, glass="on"):
    """Klass palette variables for Zen's browser chrome and loading surfaces.

    Both dark and light endpoints are emitted with light-dark() so Zen can
    switch scheme live without a restart; the current mode's level is used on
    its own side of the pair.
    """
    level = resolve_lightness(light, lightness)
    current = steam_palette_colors(active, inactive, level)
    current_is_light = relative_luminance(current["bg"]) >= 0.18
    if current_is_light:
        light_pal = current
        dark_pal = steam_palette_colors(active, inactive, 0)
    else:
        dark_pal = current
        light_pal = steam_palette_colors(active, inactive, 100)
    mapping = (
        ("bg", "bg"),
        ("surface", "surface"),
        ("raised", "raised"),
        ("selected", "deep"),
        ("control", "controlBg"),
        ("chrome", "buttonBg"),
        ("text", "text"),
        ("dim", "textDim"),
        ("accent", "accent"),
        ("border", "border"),
        ("selection", "selectionBg"),
    )
    lines = [":root {"]
    for var, key in mapping:
        lines.append(
            "  --klass-zen-%s: light-dark(%s, %s);"
            % (var, rgb_hex(light_pal[key]), rgb_hex(dark_pal[key]))
        )
    lines.append("}")
    css = "\n".join(lines) + "\n"
    current_pal = current if current_is_light else dark_pal
    css += design_zen_css(current_pal, glass)
    return css


def sync_zen_palette(profiles, active, inactive, light=False, lightness=None, glass="on"):
    if active is None or inactive is None:
        return
    css = zen_palette_css(active, inactive, light=light, lightness=lightness, glass=glass)
    state_dir = xdg_state() / "klass"
    write_text_if_changed(state_dir / ZEN_PALETTE_STATE, css)
    body = css.rstrip("\n").splitlines()
    for profile in profiles:
        user_css = profile / "chrome" / "userChrome.css"
        if not user_css.exists():
            continue
        set_managed_block(user_css, body, ZEN_PALETTE_BEGIN, ZEN_PALETTE_END)


def remember_zen_palette_css(state):
    css = read_text(xdg_state() / "klass" / ZEN_PALETTE_STATE)
    if css and state.get("zen_palette_css") != css:
        state["zen_palette_css"] = css


def remove_zen_palette_state():
    state_dir = xdg_state() / "klass"
    try:
        (state_dir / ZEN_PALETTE_STATE).unlink(missing_ok=True)
    except OSError:
        pass


def remove_zen_palette(profiles, remove_state=True):
    if remove_state:
        remove_zen_palette_state()
    for profile in profiles:
        user_css = profile / "chrome" / "userChrome.css"
        if user_css.exists():
            set_managed_block(user_css, None, ZEN_PALETTE_BEGIN, ZEN_PALETTE_END)


# ---- Zen live mod preferences ------------------------------------------------------------------

def zen_processes():
    pids = []
    try:
        entries = os.scandir("/proc")
    except OSError:
        return pids
    with entries:
        for entry in entries:
            if not entry.name.isdigit():
                continue
            try:
                with open("/proc/%s/comm" % entry.name, encoding="utf-8", errors="replace") as f:
                    comm = f.read().strip()
            except OSError:
                continue
            if comm in ("zen-bin", "zen"):
                pids.append(int(entry.name))
    return pids


def zen_active_profile(profiles, pids=None):
    if pids is None:
        pids = zen_processes()
    if not pids:
        return None
    pid_set = set(pids)
    for profile in profiles:
        try:
            target = os.readlink(profile / "lock")
        except OSError:
            continue
        match = re.search(r":\+(\d+)$", target)
        if match and int(match.group(1)) in pid_set:
            return profile
    if len(profiles) == 1:
        return profiles[0]
    return None


_ZEN_MOD_TARGETS_CACHE = {}


def zen_mod_targets(profile):
    """The installed Zen mods that contain the transparency preferences we manage.

    Each checkbox in a mod's preferences dialog is created in the order of the
    checkbox entries of its preferences.json, which is what maps the accessibility
    check boxes back to preference names.
    """
    cache_key = str(profile)
    cached = _ZEN_MOD_TARGETS_CACHE.get(cache_key)
    if cached is not None:
        return cached
    wanted = set(ZEN_TRANSPARENCY_PREFS)
    try:
        themes = json.loads((profile / "zen-themes.json").read_text(encoding="utf-8"))
    except Exception:
        themes = None
    if not isinstance(themes, dict):
        _ZEN_MOD_TARGETS_CACHE[cache_key] = []
        return []
    found = []
    for mod_id, info in themes.items():
        if not isinstance(info, dict):
            continue
        pref_file = profile / "chrome" / "zen-themes" / str(mod_id) / "preferences.json"
        try:
            entries = json.loads(pref_file.read_text(encoding="utf-8"))
        except Exception:
            continue
        if not isinstance(entries, list):
            continue
        checks = []
        for entry in entries:
            if not isinstance(entry, dict) or entry.get("type") != "checkbox":
                continue
            prop = entry.get("property")
            if not isinstance(prop, str):
                continue
            checks.append((prop, str(entry.get("label") or ""), bool(entry.get("defaultValue", False))))
        if any(prop in wanted for prop, _, _ in checks):
            found.append({
                "id": str(mod_id),
                "name": str(info.get("name") or mod_id),
                "checks": checks,
            })
    _ZEN_MOD_TARGETS_CACHE[cache_key] = found
    return found


def _a11y_get_enabled():
    out = subprocess.check_output(
        ["gdbus", "call", "--session", "--dest", "org.a11y.Bus", "--object-path", "/org/a11y/bus",
         "--method", "org.freedesktop.DBus.Properties.Get", "org.a11y.Status", "IsEnabled"],
        text=True, timeout=2,
    )
    match = re.search(r"<(\w+)>", out)
    return None if match is None else match.group(1) == "true"


def _a11y_set_enabled(enabled):
    subprocess.run(
        ["gdbus", "call", "--session", "--dest", "org.a11y.Bus", "--object-path", "/org/a11y/bus",
         "--method", "org.freedesktop.DBus.Properties.Set", "org.a11y.Status", "IsEnabled",
         "<true>" if enabled else "<false>"],
        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=3, check=False,
    )


def _a11y_walk(node, max_depth=40):
    stack = [(node, 0)]
    while stack:
        current, depth = stack.pop()
        if current is None:
            continue
        yield current
        if depth >= max_depth:
            continue
        try:
            count = min(current.get_child_count(), 200)
            children = []
            for index in range(count):
                child = current.get_child_at_index(index)
                if child is not None:
                    children.append(child)
        except Exception:
            continue
        for child in reversed(children):
            stack.append((child, depth + 1))


def _a11y_first(node, predicate):
    for item in _a11y_walk(node):
        try:
            if predicate(item):
                return item
        except Exception:
            continue
    return None


def _a11y_role(node):
    try:
        return node.get_role_name() or ""
    except Exception:
        return ""


def _a11y_name(node):
    try:
        return node.get_name() or ""
    except Exception:
        return ""


def _a11y_has_state(node, name):
    try:
        return any(state.value_nick == name for state in node.get_state_set().get_states())
    except Exception:
        return False


def _a11y_clear_cache(node):
    try:
        node.clear_cache()
    except Exception:
        pass


def _a11y_press(node):
    try:
        if node.get_n_actions() > 0:
            return bool(node.do_action(0))
    except Exception:
        pass
    return False


def _zen_atspi_open(pids=None):
    if pids is None:
        pids = zen_processes()
    pids = set(pids)
    if not pids:
        return None
    try:
        import gi
        gi.require_version("Atspi", "2.0")
        from gi.repository import Atspi
    except Exception:
        return None
    enabled_before = None
    try:
        enabled_before = _a11y_get_enabled()
    except Exception:
        enabled_before = None
    if enabled_before is False:
        _a11y_set_enabled(True)
    deadline = time.monotonic() + 3.0
    delay = 0.1
    while True:
        try:
            desktop = Atspi.get_desktop(0)
            for index in range(desktop.get_child_count()):
                app = desktop.get_child_at_index(index)
                if app is None:
                    continue
                try:
                    pid = app.get_process_id()
                    name = (app.get_name() or "").lower()
                except Exception:
                    continue
                if pid in pids and "zen" in name:
                    return {"Atspi": Atspi, "app": app, "enabled_before": enabled_before}
        except Exception:
            pass
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            break
        time.sleep(min(delay, remaining))
        delay = min(0.5, delay * 1.5)
    if enabled_before is False:
        _a11y_set_enabled(False)
    return None


def _zen_doc_has_mods(doc, mods):
    names = [mod["name"] for mod in mods]
    for node in _a11y_walk(doc, 25):
        role = _a11y_role(node)
        name = _a11y_name(node)
        if role in ("label", "heading") and any(name.startswith(prefix + " (") for prefix in names):
            return True
        if role == "page tab" and name == "Zen Mods":
            return True
    return False


def _zen_settings_doc(app, mods):
    docs = []
    for node in _a11y_walk(app):
        if _a11y_role(node) == "document web":
            docs.append(node)
    settings_docs = []
    for doc in docs:
        if _a11y_name(doc) == "Settings":
            settings_docs.append(doc)
    # A discarded/unloaded background Settings tab stays in the accessibility tree
    # as an empty document. Prefer a loaded Settings document that contains the mods.
    for doc in settings_docs:
        try:
            if doc.get_child_count() > 0 and _zen_doc_has_mods(doc, mods):
                return doc
        except Exception:
            continue
    for doc in settings_docs:
        try:
            if doc.get_child_count() > 0:
                return doc
        except Exception:
            continue
    # Localized title fallback: the preferences page is the document that has the
    # Zen Mods category or one of our mod cards in it.
    for doc in docs:
        try:
            if doc.get_child_count() <= 0:
                continue
        except Exception:
            continue
        if _zen_doc_has_mods(doc, mods):
            return doc
    return None


def _zen_accessible_settings_doc(app, mods):
    doc = _zen_settings_doc(app, mods)
    if doc is None:
        return None
    try:
        if doc.get_child_count() == 0:
            return None
    except Exception:
        return None
    return doc


def _zen_pref_meta_lines(lines, key, default):
    original = zen_read_original_lines(lines, key)
    if not original.get("present"):
        return {"present": False, "line": None, "value": "true" if default else "false"}
    line = original.get("line") or ""
    match = re.search(r",\s*(true|false)\s*\)", line)
    value = (match.group(1) == "true") if match else bool(default)
    return {"present": True, "line": line, "value": "true" if value else "false"}


def _zen_file_pref_meta(prefs_path, key, default):
    return _zen_pref_meta_lines(read_lines(prefs_path), key, default)


def _zen_doc_dialogs(doc):
    return [node for node in _a11y_walk(doc) if _a11y_role(node) == "dialog"]


def _zen_dialog_matches(dialog, mod_name):
    heading = _a11y_first(dialog, lambda n: _a11y_role(n) == "heading")
    name = _a11y_name(heading) if heading is not None else ""
    return name.startswith(mod_name + " (") or name == mod_name


def _zen_open_dialog_for(app, mods, mod_name):
    doc = _zen_accessible_settings_doc(app, mods)
    if doc is None:
        return None, None
    for dialog in _zen_doc_dialogs(doc):
        if _zen_dialog_matches(dialog, mod_name):
            return dialog, doc
    return None, doc


def _zen_close_dialog(app, mods, mod_name):
    dialog, _ = _zen_open_dialog_for(app, mods, mod_name)
    if dialog is None:
        return True
    button = _a11y_first(
        dialog,
        lambda n: _a11y_role(n) == "button" and _a11y_name(n) in ("Close", "close"),
    )
    if button is None:
        return False
    _a11y_press(button)
    deadline = time.monotonic() + 1.5
    delay = 0.05
    while True:
        dialog, _ = _zen_open_dialog_for(app, mods, mod_name)
        if dialog is None:
            return True
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            return False
        time.sleep(min(delay, remaining))
        delay = min(0.25, delay * 1.6)


def _zen_selected_pane(doc):
    tabs = []
    for node in _a11y_walk(doc, 20):
        if _a11y_role(node) == "page tab":
            name = _a11y_name(node)
            if name:
                tabs.append((name, node))
    for name, node in tabs:
        if _a11y_has_state(node, "selected") and not (
            node.get_parent() is not None and _a11y_role(node.get_parent()) == "page tab list"
        ):
            return name
    for name, node in tabs:
        if _a11y_has_state(node, "selected"):
            return name
    return None


def _zen_show_mods_pane(app, mods):
    doc = _zen_accessible_settings_doc(app, mods)
    if doc is None:
        return None
    tab = _a11y_first(
        doc,
        lambda n: _a11y_role(n) == "page tab" and _a11y_name(n) == "Zen Mods",
    )
    if tab is None:
        return None
    if not _a11y_has_state(tab, "selected"):
        _a11y_press(tab)
        deadline = time.monotonic() + 0.5
        delay = 0.05
        while True:
            _a11y_clear_cache(tab)
            if _a11y_has_state(tab, "selected"):
                break
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                break
            time.sleep(min(delay, remaining))
            delay = min(0.2, delay * 1.5)
    return _zen_accessible_settings_doc(app, mods)


def _zen_restore_pane(app, mods, pane_name):
    if not pane_name:
        return
    doc = _zen_accessible_settings_doc(app, mods)
    if doc is None:
        return
    # Dialogs hide the pane navigation; only restore when no modal is open.
    if _zen_doc_dialogs(doc):
        return
    tab = _a11y_first(
        doc,
        lambda n: _a11y_role(n) == "page tab" and _a11y_name(n) == pane_name,
    )
    if tab is not None and not _a11y_has_state(tab, "selected"):
        _a11y_press(tab)


def _zen_find_configure_button(app, mods, mod_name):
    doc = _zen_accessible_settings_doc(app, mods)
    if doc is None:
        return None
    label = _a11y_first(
        doc,
        lambda n: _a11y_role(n) == "label" and _a11y_name(n).startswith(mod_name + " ("),
    )
    if label is None:
        return None
    parent = label.get_parent()
    if parent is None:
        return None
    try:
        index = label.get_index_in_parent()
        count = parent.get_child_count()
    except Exception:
        return None
    for position in range(index + 1, min(count, index + 24)):
        sibling = parent.get_child_at_index(position)
        if sibling is None:
            continue
        role = _a11y_role(sibling)
        if role == "button":
            name = _a11y_name(sibling)
            if name == "Remove mod":
                break
            if name == "":
                return sibling
    return None


def _zen_open_mod_dialog(app, mods, mod_name):
    dialog, _ = _zen_open_dialog_for(app, mods, mod_name)
    if dialog is not None:
        return dialog, False
    # Another modal is open: do not close the user's dialog just to reach this mod.
    doc = _zen_accessible_settings_doc(app, mods)
    if doc is None:
        deadline = time.monotonic() + 1.5
        delay = 0.05
        while doc is None:
            try:
                app.clear_cache()
            except Exception:
                pass
            doc = _zen_accessible_settings_doc(app, mods)
            if doc is not None:
                break
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                break
            time.sleep(min(delay, remaining))
            delay = min(0.25, delay * 1.5)
    if doc is None or _zen_doc_dialogs(doc):
        return None, False
    _zen_show_mods_pane(app, mods)
    deadline = time.monotonic() + 2.0
    delay = 0.1
    button = None
    while True:
        button = _zen_find_configure_button(app, mods, mod_name)
        if button is not None:
            break
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            break
        time.sleep(min(delay, remaining))
        delay = min(0.35, delay * 1.5)
    if button is None:
        return None, False
    _a11y_press(button)
    deadline = time.monotonic() + 2.0
    delay = 0.05
    while True:
        dialog, _ = _zen_open_dialog_for(app, mods, mod_name)
        if dialog is not None:
            return dialog, True
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            break
        time.sleep(min(delay, remaining))
        delay = min(0.25, delay * 1.5)
    return None, False


def _zen_dialog_checkboxes(app, mods, mod_name):
    dialog, _ = _zen_open_dialog_for(app, mods, mod_name)
    if dialog is None:
        return None, None
    boxes = [node for node in _a11y_walk(dialog) if _a11y_role(node) == "check box"]
    return dialog, boxes


def _zen_find_atspi_app(Atspi, pids):
    try:
        desktop = Atspi.get_desktop(0)
        for index in range(desktop.get_child_count()):
            app = desktop.get_child_at_index(index)
            if app is None:
                continue
            try:
                if app.get_process_id() in pids and "zen" in (app.get_name() or "").lower():
                    return app
            except Exception:
                continue
    except Exception:
        pass
    return None


def _zen_wait_settings_doc(Atspi, pids, mods, timeout=3.0, app=None):
    deadline = time.monotonic() + timeout
    last = None
    delay = 0.1
    while True:
        if app is None:
            app = _zen_find_atspi_app(Atspi, pids)
        if app is not None:
            doc = _zen_accessible_settings_doc(app, mods)
            if doc is not None:
                last = (app, doc)
                # Make sure it has the mod list or a dialog underneath it.
                if _a11y_first(doc, lambda n: _a11y_role(n) == "dialog" or (
                    _a11y_role(n) == "page tab" and _a11y_name(n) == "Zen Mods"
                )) is not None:
                    return app, doc
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            break
        time.sleep(min(delay, remaining))
        delay = min(0.4, delay * 1.5)
    return last if last is not None else (None, None)


def _zen_zen_launcher(pids=None):
    running = list(pids) if pids is not None else zen_processes()
    if not running:
        return None
    try:
        exe = Path(os.readlink("/proc/%d/exe" % running[0]))
    except Exception:
        exe = None
    candidates = []
    if exe is not None:
        candidates.extend([exe.with_name("zen"), exe])
    candidates.extend([Path("/opt/zen-browser-bin/zen"), Path("/opt/zen-browser-bin/zen-bin")])
    for candidate in candidates:
        if candidate.exists() and os.access(candidate, os.X_OK):
            return candidate
    return None


def _zen_open_background_settings(pids=None):
    launcher = _zen_zen_launcher(pids)
    if launcher is None:
        return False
    try:
        subprocess.run(
            [str(launcher), "--url-background", "about:preferences#zenMarketplace"],
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
            timeout=5, check=False,
        )
        return True
    except Exception:
        return False


def zen_live_sync(profile, desired, open_settings=True, pids=None):
    """Set the target Zen mod checkboxes to desired values in the running Zen.

    Works on an already open Zen settings modal / the Settings tab through AT-SPI
    in the background: nothing is focused, no tab is selected and no window is
    touched. Mod preferences whose dialog is not available are read from prefs.js;
    if they need changing without their dialog being reachable, the sync is
    refused (returns None) and the caller falls back to the file update.
    Returns the preferences' values before the change, or None when unavailable.
    """
    if not desired:
        return {}
    mods = zen_mod_targets(profile)
    if not mods:
        return None
    target_mods = []
    for mod in mods:
        relevant = [(prop, label, default) for prop, label, default in mod["checks"] if prop in desired]
        if relevant:
            target_mods.append((mod, relevant))
    if not target_mods:
        return {}
    prefs_path = profile / "prefs.js"
    if pids is None:
        pids = zen_processes()
    ctx = _zen_atspi_open(pids)
    if ctx is None:
        return None
    prefs_lines = None
    try:
        Atspi = ctx["Atspi"]
        app_pids = set(pids)
        app, doc = _zen_wait_settings_doc(Atspi, app_pids, mods, timeout=1.5, app=ctx.get("app"))
        if doc is None and open_settings:
            if _zen_open_background_settings(app_pids):
                app, doc = _zen_wait_settings_doc(Atspi, app_pids, mods, timeout=3.0, app=app)
        if doc is None:
            return None
        open_dialogs = _zen_doc_dialogs(doc)
        open_mod = None
        if open_dialogs:
            if len(open_dialogs) != 1:
                return None
            for mod, _ in target_mods:
                if _zen_dialog_matches(open_dialogs[0], mod["name"]):
                    open_mod = mod
                    break
        pane_before = _zen_selected_pane(doc) if open_mod is None else None

        # Current states: exact from the open modal, from prefs.js for the others.
        before = {}
        diffs = []  # (mod, relevant list, {prop: want})
        for mod, relevant in target_mods:
            if open_mod is not None and mod["name"] == open_mod["name"]:
                dialog = open_dialogs[0]
                boxes = [node for node in _a11y_walk(dialog) if _a11y_role(node) == "check box"]
                by_name = {}
                for box in boxes:
                    by_name.setdefault(_a11y_name(box), box)
                mapping = {}
                if all(label in by_name for _, label, _ in relevant) and len(boxes) >= len(relevant):
                    for prop, label, default in relevant:
                        mapping[prop] = (by_name[label], default)
                elif len(boxes) == len(mod["checks"]):
                    for (prop, label, default), box in zip(mod["checks"], boxes):
                        mapping[prop] = (box, default)
                else:
                    return None
                mod_diffs = {}
                for prop, label, default in relevant:
                    if prop not in mapping:
                        return None
                    box, default = mapping[prop]
                    checked = _a11y_has_state(box, "checked")
                    before[prop] = {
                        "present": checked != bool(default),
                        "line": None,
                        "value": "true" if checked else "false",
                    }
                    want = bool(desired[prop])
                    if checked != want:
                        mod_diffs[prop] = (want, box)
                if mod_diffs:
                    diffs.append((mod, relevant, mod_diffs, True))
            else:
                if prefs_lines is None:
                    prefs_lines = read_lines(prefs_path)
                mod_diffs = {}
                for prop, label, default in relevant:
                    meta = _zen_pref_meta_lines(prefs_lines, prop, default)
                    before[prop] = meta
                    want = bool(desired[prop])
                    if zen_pref_bool(meta) != want:
                        mod_diffs[prop] = (want, None)
                if mod_diffs:
                    diffs.append((mod, relevant, mod_diffs, False))
        if not diffs:
            return before

        changed = []
        try:
            # If a different modal is open and changes are needed elsewhere, close
            # it (in the background) and reopen it afterwards.
            closed_preexisting = None
            if open_mod is not None and any(not is_open for _, _, _, is_open in diffs):
                if not _zen_close_dialog(app, mods, open_mod["name"]):
                    return None
                closed_preexisting = open_mod["name"]
                time.sleep(0.05)
                if _zen_accessible_settings_doc(app, mods) is None:
                    # The hidden tab's page tree went away with the modal.
                    _zen_open_mod_dialog(app, mods, closed_preexisting)
                    return None
                pane_before = _zen_selected_pane(_zen_settings_doc(app, mods))
            for mod, relevant, mod_diffs, is_open in diffs:
                if is_open:
                    dialog = _zen_open_dialog_for(app, mods, mod["name"])[0]
                    opened = False
                else:
                    dialog, opened = _zen_open_mod_dialog(app, mods, mod["name"])
                if dialog is None:
                    # Undo any toggles already made.
                    for undo_mod, undo_props in reversed(changed):
                        undo_dialog, undo_opened = _zen_open_mod_dialog(app, mods, undo_mod)
                        if undo_dialog is None:
                            break
                        undo_boxes = [n for n in _a11y_walk(undo_dialog) if _a11y_role(n) == "check box"]
                        by_name = {}
                        for box in undo_boxes:
                            by_name.setdefault(_a11y_name(box), box)
                        undo_checks = next((m["checks"] for m in mods if m["name"] == undo_mod), [])
                        if all(label in by_name for _, label, _ in undo_checks) and undo_boxes:
                            undo_map = {prop: by_name[label] for prop, label, _ in undo_checks}
                        else:
                            undo_map = {prop: box for (prop, _, _), box in zip(undo_checks, undo_boxes)}
                        for prop, was in undo_props.items():
                            box = undo_map.get(prop)
                            if box is None:
                                continue
                            is_checked = _a11y_has_state(box, "checked")
                            if is_checked != was:
                                _a11y_press(box)
                                time.sleep(0.1)
                        if undo_opened:
                            _zen_close_dialog(app, mods, undo_mod)
                    if closed_preexisting:
                        _zen_open_mod_dialog(app, mods, closed_preexisting)
                    return None
                boxes = [node for node in _a11y_walk(dialog) if _a11y_role(node) == "check box"]
                by_name = {}
                for box in boxes:
                    by_name.setdefault(_a11y_name(box), box)
                mapping = {}
                if all(label in by_name for _, label, _ in relevant) and len(boxes) >= len(relevant):
                    for prop, label, default in relevant:
                        mapping[prop] = (by_name[label], default)
                elif len(boxes) == len(mod["checks"]):
                    for (prop, label, default), box in zip(mod["checks"], boxes):
                        mapping[prop] = (box, default)
                else:
                    if opened:
                        _zen_close_dialog(app, mods, mod["name"])
                    return None
                live_before = {}
                for prop, label, default in relevant:
                    if prop not in mapping:
                        if opened:
                            _zen_close_dialog(app, mods, mod["name"])
                        return None
                    box, default = mapping[prop]
                    checked = _a11y_has_state(box, "checked")
                    live_before[prop] = checked
                    if not is_open:
                        before[prop] = {
                            "present": checked != bool(default),
                            "line": None,
                            "value": "true" if checked else "false",
                        }
                for prop, (want, old_box) in mod_diffs.items():
                    box, default = mapping[prop]
                    checked = live_before[prop]
                    if checked == want:
                        continue
                    ok = False
                    for _ in range(2):
                        _a11y_press(box)
                        poll_deadline = time.monotonic() + 0.3
                        delay = 0.03
                        while True:
                            _a11y_clear_cache(box)
                            if _a11y_has_state(box, "checked") == want:
                                ok = True
                                break
                            remaining = poll_deadline - time.monotonic()
                            if remaining <= 0:
                                break
                            time.sleep(min(delay, remaining))
                            delay = min(0.12, delay * 1.5)
                        if ok:
                            break
                    if not ok:
                        if opened:
                            _zen_close_dialog(app, mods, mod["name"])
                        return None
                    changed.append((mod["name"], {prop: checked}))
                if opened:
                    _zen_close_dialog(app, mods, mod["name"])
            if closed_preexisting:
                _zen_open_mod_dialog(app, mods, closed_preexisting)
            elif pane_before:
                _zen_restore_pane(app, mods, pane_before)
            return before
        finally:
            pass
    finally:
        if ctx.get("enabled_before") is False:
            _a11y_set_enabled(False)


def zen_pref_bool(meta):
    if not isinstance(meta, dict):
        return False
    value = meta.get("value")
    if isinstance(value, bool):
        return value
    if isinstance(value, str):
        if value.strip().lower() == "true":
            return True
        if value.strip().lower() == "false":
            return False
    line = meta.get("line")
    if isinstance(line, str):
        match = re.search(r",\s*(true|false)\s*\)", line)
        if match:
            return match.group(1) == "true"
    return False


def zen_live_meta(value):
    return {"present": True, "line": None, "value": "true" if value else "false"}


def zen_prefs_match(profile, desired):
    prefs_path = profile / "prefs.js"
    defaults = {}
    for mod in zen_mod_targets(profile):
        for prop, _label, default in mod["checks"]:
            defaults[prop] = default
    prefs_lines = read_lines(prefs_path)
    for key, want in desired.items():
        meta = _zen_pref_meta_lines(prefs_lines, key, defaults.get(key, False))
        if zen_pref_bool(meta) != bool(want):
            return False
    return True


ZEN_EXTENSION_ID = "klass-zen@local"
BEGIN_ZEN_EXTENSION = "// BEGIN KLASS ZEN EXTENSION"
END_ZEN_EXTENSION = "// END KLASS ZEN EXTENSION"
BEGIN_ZEN_EXTENSION_CSS = "/* BEGIN KLASS ZEN EXTENSION */"
END_ZEN_EXTENSION_CSS = "/* END KLASS ZEN EXTENSION */"
BEGIN_ZEN_DEFAULTS = "// BEGIN KLASS ZEN DEFAULTS"
END_ZEN_DEFAULTS = "// END KLASS ZEN DEFAULTS"
# These keep side-loaded extensions usable; resetting them while Zen restarts
# would make the Klass Zen extension itself impossible to re-enable.
ZEN_DEFAULT_BLOCK_SKIP = {
    "xpinstall.signatures.required",
    "extensions.autoDisableScopes",
}

# Built-in Zen defaults for every preference Klass may override. When the
# extension is missing or disabled these values are written back only where a
# Klass-managed override was present, so Zen returns to its default behaviour.
ZEN_PREF_DEFAULTS = {
    "browser.tabs.allow_transparent_browser": False,
    "zen.widget.linux.transparency": False,
    "mod.sameerasw.zen_transparent_sidebar_enabled": False,
    "mod.sameerasw.zen_transparent_glance_enabled": False,
    "theme.better_find_bar.transparent_background": False,
    "toolkit.legacyUserProfileCustomizations.stylesheets": False,
    "zen.theme.content-element-separation": 8,
    "xpinstall.signatures.required": True,
    "extensions.autoDisableScopes": 15,
    "ui.context_menus.after_mouseup": False,
}


def zen_extension_files(profile):
    profile = Path(profile)
    ext_dir = profile / "extensions"
    return [ext_dir / (ZEN_EXTENSION_ID + ".xpi"), ext_dir / ZEN_EXTENSION_ID]


def zen_extension_entry(profile):
    try:
        data = json.loads((Path(profile) / "extensions.json").read_text(encoding="utf-8"))
    except Exception:
        return None
    if not isinstance(data, dict):
        return None
    for addon in data.get("addons") or []:
        if isinstance(addon, dict) and addon.get("id") == ZEN_EXTENSION_ID:
            return addon
    return None


def zen_extension_installed(profile=None):
    profiles = [Path(profile)] if profile is not None else zen_profile_dirs()
    for candidate in profiles:
        entry = zen_extension_entry(candidate)
        if isinstance(entry, dict):
            entry_path = entry.get("path")
            if isinstance(entry_path, str) and entry_path and Path(entry_path).exists():
                return True
        if any(path.exists() for path in zen_extension_files(candidate)):
            return True
    return False


def zen_master_enabled():
    raw = read_text(xdg_state() / "klass" / "zen-enabled")
    if raw is None:
        return True
    return raw.strip().lower() not in ("off", "false", "0", "no", "disabled")


def zen_extension_enabled(profile):
    """True only when the Klass Zen extension is installed and enabled in this profile."""
    if not zen_master_enabled():
        return False
    profile = Path(profile)
    files_exist = any(path.exists() for path in zen_extension_files(profile))
    entry = zen_extension_entry(profile)
    if entry is None:
        # A freshly side-loaded XPI may not be in extensions.json until Zen
        # starts; the file itself is the only state available in that case.
        return files_exist
    if entry.get("pendingUninstall"):
        return False
    # The add-ons manager's enable/disable toggle is authoritative; do not
    # require the extension to be active in the current browser session, since
    # the bridge/default restoration must already follow the toggle.
    for key in ("userDisabled", "appDisabled", "embedderDisabled", "softDisabled"):
        if entry.get(key):
            return False
    entry_path = entry.get("path")
    if isinstance(entry_path, str) and entry_path:
        if not Path(entry_path).exists():
            return False
        return True
    return files_exist


def zen_pref_keys_from_lines(lines):
    keys = set()
    for line in lines or []:
        match = re.match(r'^\s*user_pref\("([^"]+)"\s*,', line)
        if match:
            keys.add(match.group(1))
    return keys


def zen_capture_managed_block(path, begin, end):
    text = read_text(path)
    if not text:
        return None
    match = _managed_block_pattern(begin, end).search(text)
    if match is None:
        return None
    lines = match.group(0).splitlines()
    if len(lines) >= 2 and lines[0].strip() == begin and lines[-1].strip() == end:
        return lines[1:-1]
    return None


def zen_default_prefs(profile):
    defaults = dict(ZEN_PREF_DEFAULTS)
    for mod in zen_mod_targets(profile):
        for prop, _label, default in mod["checks"]:
            if prop in defaults:
                defaults[prop] = bool(default)
    return defaults


def zen_reset_prefs_to_defaults(profile, keys):
    profile = Path(profile)
    prefs_path = profile / "prefs.js"
    if not prefs_path.exists() or not keys:
        return False
    defaults = zen_default_prefs(profile)
    lines = read_lines(prefs_path)
    changed = False
    for key in sorted(keys):
        if key not in defaults:
            continue
        pat = zen_pref_regex(key)
        current = None
        for line in lines:
            match = pat.match(line.rstrip("\r\n"))
            if match:
                current = match.group(1).strip()
                break
        if current is None:
            continue
        expected = zen_pref_expr(defaults[key])
        if current != expected:
            lines = zen_set_pref_lines(lines, key, expected)
            changed = True
    if changed:
        return write_if_changed(prefs_path, lines)
    return False


def zen_profile_running(profile):
    """True when the Zen process owns this profile's lock right now."""
    profile = Path(profile)
    pids = set(zen_processes())
    if not pids:
        return False
    try:
        target = os.readlink(profile / "lock")
    except OSError:
        return False
    match = re.search(r":\+(\d+)$", target)
    return bool(match and int(match.group(1)) in pids)


def zen_reset_profile(profile, state, persist_defaults=True):
    """Remove every Klass-owned Zen change from a profile and restore defaults."""
    profile = Path(profile)
    user_css = profile / "chrome" / "userChrome.css"
    user_js = profile / "user.js"
    backup_root = state.setdefault("zen_extension_backup", {})
    backup = backup_root.setdefault(str(profile), {})
    keys = {"ui.context_menus.after_mouseup"}
    had_backup = bool(backup)
    had_artifacts = bool(backup)
    for kind, path, begin, end in (
        ("palette", user_css, ZEN_PALETTE_BEGIN, ZEN_PALETTE_END),
        ("extension_css", user_css, BEGIN_ZEN_EXTENSION_CSS, END_ZEN_EXTENSION_CSS),
        ("extension_js", user_js, BEGIN_ZEN_EXTENSION, END_ZEN_EXTENSION),
        ("glass_js", user_js, BEGIN_ZEN, END_ZEN),
    ):
        body = zen_capture_managed_block(path, begin, end)
        if body is None:
            continue
        had_artifacts = True
        keys.update(zen_pref_keys_from_lines(body))
        if kind in ("extension_css", "extension_js") and kind not in backup:
            backup[kind] = body
            had_backup = True
        set_managed_block(path, None, begin, end)
    legacy = state.get("zen") or {}
    legacy_prefs = (legacy.get("prefs") or {}).get(str(profile)) or {}
    if legacy_prefs:
        had_artifacts = True
        keys.update(legacy_prefs.keys())
    if had_artifacts:
        # A previously applied integration may have persisted additional
        # transparency/setup prefs in prefs.js; put every managed pref back on
        # its Zen default while the extension is absent/disabled.
        keys.update(ZEN_PREF_DEFAULTS.keys())
    zen_reset_prefs_to_defaults(profile, keys)
    if persist_defaults and had_artifacts and zen_profile_running(profile):
        # Zen rewrites prefs.js from memory on exit, which would restore the
        # Klass values after this reset. Keep a user.js defaults block so the
        # next start overrides them; enabling the extension removes it again.
        defaults = zen_default_prefs(profile)
        block_keys = sorted(
            key for key in keys
            if key in defaults and key not in ZEN_DEFAULT_BLOCK_SKIP
        )
        block_lines = [
            'user_pref("%s", %s);' % (key, zen_pref_expr(defaults[key]))
            for key in block_keys
        ]
        if block_lines:
            set_managed_block(user_js, block_lines, BEGIN_ZEN_DEFAULTS, END_ZEN_DEFAULTS)
        else:
            set_managed_block(user_js, None, BEGIN_ZEN_DEFAULTS, END_ZEN_DEFAULTS)
    else:
        set_managed_block(user_js, None, BEGIN_ZEN_DEFAULTS, END_ZEN_DEFAULTS)
    if had_artifacts:
        restore_zen_internet_bridge(profile)
    if had_backup:
        backup_root[str(profile)] = backup
    else:
        backup_root.pop(str(profile), None)
    if not backup_root:
        state.pop("zen_extension_backup", None)


def zen_restore_extension_blocks(profile, state):
    profile = Path(profile)
    user_css = profile / "chrome" / "userChrome.css"
    user_js = profile / "user.js"
    set_managed_block(user_js, None, BEGIN_ZEN_DEFAULTS, END_ZEN_DEFAULTS)
    backup_root = state.get("zen_extension_backup")
    if not isinstance(backup_root, dict):
        return
    backup = backup_root.get(str(profile))
    if not backup:
        return
    for kind, path, begin, end in (
        ("extension_css", user_css, BEGIN_ZEN_EXTENSION_CSS, END_ZEN_EXTENSION_CSS),
        ("extension_js", user_js, BEGIN_ZEN_EXTENSION, END_ZEN_EXTENSION),
    ):
        body = backup.get(kind)
        if body is not None:
            set_managed_block(path, body, begin, end)
    backup_root.pop(str(profile), None)
    if not backup_root:
        state.pop("zen_extension_backup", None)


def reset_zen_all(state):
    profiles = zen_profile_dirs()
    if not profiles:
        state.pop("zen", None)
        state.pop("zen_palette", None)
        return
    if "zen_internet" in state:
        apply_zen_internet("on", state, profiles=profiles)
    for profile in profiles:
        zen_reset_profile(profile, state, persist_defaults=False)
    remove_zen_palette_state()
    state.pop("zen", None)
    state.pop("zen_palette", None)
    state.pop("zen_palette_css", None)


def sync_zen_extension_state(state):
    """Re-apply or reset Zen integration from the profile's extension state."""
    profiles = zen_profile_dirs()
    if not profiles:
        return
    enabled = [profile for profile in profiles if zen_extension_enabled(profile)]
    disabled = [profile for profile in profiles if profile not in enabled]
    remember_zen_palette_css(state)
    if "zen_internet" in state:
        apply_zen_internet("on", state, profiles=profiles)
    for profile in disabled:
        zen_reset_profile(profile, state)
    if enabled:
        saved = state.get("zen_palette") or {}
        active = saved.get("active")
        inactive = saved.get("inactive")
        if active and inactive:
            sync_zen_palette(
                enabled,
                tuple(active),
                tuple(inactive),
                light=bool(saved.get("light")),
                lightness=saved.get("lightness"),
            )
        else:
            palette_state = xdg_state() / "klass" / ZEN_PALETTE_STATE
            palette_css = read_text(palette_state) or state.get("zen_palette_css") or ""
            if palette_css:
                write_text_if_changed(palette_state, palette_css)
                body = palette_css.rstrip("\n").splitlines()
                for profile in enabled:
                    user_css = profile / "chrome" / "userChrome.css"
                    set_managed_block(user_css, body, ZEN_PALETTE_BEGIN, ZEN_PALETTE_END)
    else:
        remove_zen_palette_state()
    user_lines = ['user_pref("%s", true);' % key for key in ZEN_REQUIRED_PREFS]
    for profile in enabled:
        zen_restore_extension_blocks(profile, state)
        set_managed_block(profile / "user.js", user_lines, BEGIN_ZEN, END_ZEN)
    state.pop("zen", None)


def apply_zen(glass, state, active=None, inactive=None, light=False, lightness=None):
    profiles = zen_profile_dirs()
    if not profiles:
        return
    enabled = [profile for profile in profiles if zen_extension_enabled(profile)]
    disabled = [profile for profile in profiles if profile not in enabled]
    remember_zen_palette_css(state)
    if active is not None and inactive is not None and (enabled or "zen_palette" in state):
        state["zen_palette"] = {
            "active": list(active),
            "inactive": list(inactive),
            "light": bool(light),
            "lightness": lightness,
        }
    # Restore any setting changed by the old Zen Mods / Zen Internet integration
    # on both enabled and disabled profiles; the extension owns runtime control.
    if "zen_internet" in state:
        apply_zen_internet("on", state, profiles=profiles)
    for profile in disabled:
        zen_reset_profile(profile, state)
    if enabled and active is not None and inactive is not None:
        sync_zen_palette(enabled, active, inactive, light=light, lightness=lightness, glass=glass)
        css = read_text(xdg_state() / "klass" / ZEN_PALETTE_STATE)
        if css:
            state["zen_palette_css"] = css
    elif enabled:
        remove_zen_palette(enabled)

    else:
        remove_zen_palette_state()
    # The Klass Zen extension owns runtime transparency while it is installed
    # and enabled. Only then keep the transparency prefs it relies on in
    # user.js; disabled/missing profiles were reset to Zen's defaults above.
    user_lines = ['user_pref("%s", true);' % key for key in ZEN_REQUIRED_PREFS]
    for profile in enabled:
        zen_restore_extension_blocks(profile, state)
        set_managed_block(profile / "user.js", user_lines, BEGIN_ZEN, END_ZEN)
    state.pop("zen", None)


# ---- Zen Internet extension ----------------------------------------------------------------------

ZEN_INTERNET_EXTENSION_ID = "{91aa3897-2634-4a8a-9092-279db23a7689}"
ZEN_INTERNET_SETTINGS_KEY = "transparentZenSettings"
SC_HEADER = 0xFFF10000
SC_OBJECT = 0xFFFF0008
SC_ARRAY = 0xFFFF0007
SC_END = 0xFFFF0013
SC_STRING = 0xFFFF0004
SC_BOOLEAN = 0xFFFF0002
SC_BIGINT = 0xFFFF001D
SC_DATE = 0xFFFF0005
SC_REGEXP = 0xFFFF0006
SC_FLOAT_MAX = 0xFFF00000


_SNAPPY_LIB = None


def _snappy():
    global _SNAPPY_LIB
    if _SNAPPY_LIB is not None:
        return _SNAPPY_LIB
    name = ctypes.util.find_library("snappy") or "libsnappy.so.1"
    lib = ctypes.CDLL(name)
    lib.snappy_uncompressed_length.argtypes = [ctypes.c_char_p, ctypes.c_size_t, ctypes.POINTER(ctypes.c_size_t)]
    lib.snappy_uncompressed_length.restype = ctypes.c_int
    lib.snappy_uncompress.argtypes = [ctypes.c_char_p, ctypes.c_size_t, ctypes.c_char_p, ctypes.POINTER(ctypes.c_size_t)]
    lib.snappy_uncompress.restype = ctypes.c_int
    lib.snappy_max_compressed_length.argtypes = [ctypes.c_size_t]
    lib.snappy_max_compressed_length.restype = ctypes.c_size_t
    lib.snappy_compress.argtypes = [ctypes.c_char_p, ctypes.c_size_t, ctypes.c_char_p, ctypes.POINTER(ctypes.c_size_t)]
    lib.snappy_compress.restype = ctypes.c_int
    _SNAPPY_LIB = lib
    return lib


def snappy_decompress(data):
    lib = _snappy()
    src = ctypes.create_string_buffer(data)
    length = ctypes.c_size_t(0)
    if lib.snappy_uncompressed_length(src, len(data), ctypes.byref(length)) != 0:
        raise ValueError("invalid snappy data")
    out = ctypes.create_string_buffer(length.value)
    actual = ctypes.c_size_t(length.value)
    if lib.snappy_uncompress(src, len(data), out, ctypes.byref(actual)) != 0:
        raise ValueError("could not decompress snappy data")
    return out.raw[: actual.value]


def snappy_compress(data):
    lib = _snappy()
    maxlen = lib.snappy_max_compressed_length(len(data))
    out = ctypes.create_string_buffer(maxlen)
    actual = ctypes.c_size_t(maxlen)
    if lib.snappy_compress(data, len(data), out, ctypes.byref(actual)) != 0:
        raise ValueError("could not compress snappy data")
    return out.raw[: actual.value]


def _sc_pair(data, pos):
    return struct.unpack_from("<II", data, pos)


def _sc_skip(data, pos):
    value, tag = _sc_pair(data, pos)
    pos += 8
    if tag == SC_STRING:
        length = value & 0x3FFFFFFF
        nbytes = length if (value & 0x80000000) else length * 2
        pos += nbytes
        pos = (pos + 7) & ~7
    elif tag in (SC_OBJECT, SC_ARRAY):
        is_object = tag == SC_OBJECT
        while True:
            _, next_tag = _sc_pair(data, pos)
            if next_tag == SC_END:
                pos += 8
                break
            if is_object:
                pos = _sc_skip(data, pos)  # key
            pos = _sc_skip(data, pos)  # value
    elif tag == SC_BIGINT:
        length = value & 0x7FFFFFFF
        pos += length * 8
        pos = (pos + 7) & ~7
    elif tag in (SC_DATE, SC_REGEXP):
        pos += 8
        pos = (pos + 7) & ~7
    return pos


def structured_clone_set_bool(data, key, new_value):
    """Set a top-level boolean property in a SpiderMonkey structured clone blob."""
    b = bytearray(data)
    value, tag = _sc_pair(b, 0)
    if tag != SC_HEADER:
        return None, None
    pos = 8
    _, tag = _sc_pair(b, pos)
    pos += 8
    if tag != SC_OBJECT:
        return None, None
    while pos + 8 <= len(b):
        value, tag = _sc_pair(b, pos)
        if tag == SC_END:
            break
        if tag != SC_STRING:
            return None, None
        length = value & 0x3FFFFFFF
        latin1 = bool(value & 0x80000000)
        start = pos + 8
        nbytes = length if latin1 else length * 2
        try:
            name = bytes(b[start : start + nbytes]).decode("latin1" if latin1 else "utf-16-le")
        except Exception:
            return None, None
        val_pos = (start + nbytes + 7) & ~7
        vdata, vtag = _sc_pair(b, val_pos)
        if name == key and vtag == SC_BOOLEAN:
            old = bool(vdata)
            struct.pack_into("<I", b, val_pos, 1 if new_value else 0)
            return bytes(b), old
        pos = _sc_skip(b, val_pos)
    return None, None


def _zen_key_blob(key):
    return b"0" + bytes((ord(ch) + 1) if ord(ch) < 128 else ord(ch) for ch in key)


_ZEN_INTERNET_DB_CACHE = {}


def find_zen_internet_databases(profile):
    cache_key = str(profile)
    cached = _ZEN_INTERNET_DB_CACHE.get(cache_key)
    if cached is not None:
        return cached
    storage = profile / "storage" / "default"
    if not storage.is_dir():
        _ZEN_INTERNET_DB_CACHE[cache_key] = []
        return []
    key_blob = _zen_key_blob(ZEN_INTERNET_SETTINGS_KEY)
    found = []
    for origin in storage.glob("moz-extension+++*"):
        idb = origin / "idb"
        if not idb.is_dir():
            continue
        for db in idb.glob("*.sqlite"):
            conn = None
            try:
                conn = sqlite3.connect("file:" + str(db) + "?mode=ro", uri=True, timeout=1)
                row = conn.execute("SELECT data FROM object_data WHERE key = ?", (key_blob,)).fetchone()
                if row is not None and isinstance(row[0], (bytes, bytearray)):
                    found.append(db)
            except Exception:
                continue
            finally:
                if conn is not None:
                    try:
                        conn.close()
                    except Exception:
                        pass
    _ZEN_INTERNET_DB_CACHE[cache_key] = found
    return found


def zen_internet_set_bool(profile, key, desired):
    """Set one top-level boolean in the extension's local storage blob.

    Returns (results, ok). Each result is (db, old, success). The write is
    verified by reading the row back; SQLite may be busy while Zen is running.
    """
    key_blob = _zen_key_blob(ZEN_INTERNET_SETTINGS_KEY)
    results = []
    databases = find_zen_internet_databases(profile)
    if not databases:
        return results, False
    for db in databases:
        ok = False
        old = None
        for _attempt in range(4):
            conn = None
            try:
                conn = sqlite3.connect(str(db), timeout=10)
                conn.execute("PRAGMA busy_timeout=8000")
                row = conn.execute("SELECT data FROM object_data WHERE key = ?", (key_blob,)).fetchone()
                if not row or not isinstance(row[0], (bytes, bytearray)):
                    break
                uncompressed = snappy_decompress(bytes(row[0]))
                updated, old = structured_clone_set_bool(uncompressed, key, desired)
                if updated is None:
                    break
                if old == desired:
                    ok = True
                    break
                conn.execute("UPDATE object_data SET data = ? WHERE key = ?",
                             (snappy_compress(updated), key_blob))
                conn.commit()
                check = conn.execute("SELECT data FROM object_data WHERE key = ?", (key_blob,)).fetchone()
                if check and isinstance(check[0], (bytes, bytearray)):
                    checked, now = structured_clone_set_bool(snappy_decompress(bytes(check[0])), key, desired)
                    if checked is not None and now == desired:
                        ok = True
                        break
            except Exception:
                pass
            finally:
                if conn is not None:
                    try:
                        conn.close()
                    except Exception:
                        pass
            time.sleep(0.25)
        results.append((db, old, ok))
    return results, bool(results) and all(item[2] for item in results)


def zen_internet_get_bool(profile, key):
    key_blob = _zen_key_blob(ZEN_INTERNET_SETTINGS_KEY)
    for db in find_zen_internet_databases(profile):
        conn = None
        try:
            conn = sqlite3.connect("file:" + str(db) + "?mode=ro", uri=True, timeout=2)
            row = conn.execute("SELECT data FROM object_data WHERE key = ?", (key_blob,)).fetchone()
            if not row or not isinstance(row[0], (bytes, bytearray)):
                continue
            uncompressed = snappy_decompress(bytes(row[0]))
            _updated, old = structured_clone_set_bool(uncompressed, key, True)
            if old is not None:
                return old
        except Exception:
            continue
        finally:
            if conn is not None:
                try:
                    conn.close()
                except Exception:
                    pass
    return None




def restore_zen_internet_bridge(profile):
    """Undo the extension bridge's paused Zen Internet styling state.

    The bridge stores the original enableStyling value under BACKUP_KEY and
    sets transparentZenSettings.enableStyling=false while Klass owns pages.
    When the Klass extension is disabled/uninstalled that pause must be undone,
    otherwise Zen Internet stays disabled after a restart.
    """
    settings_key = _zen_key_blob(ZEN_INTERNET_SETTINGS_KEY)
    backup_key = _zen_key_blob("_klassOriginalStyling")
    for db in find_zen_internet_databases(profile):
        conn = None
        try:
            conn = sqlite3.connect(str(db), timeout=10)
            conn.execute("PRAGMA busy_timeout=8000")
            backup = conn.execute(
                "SELECT data FROM object_data WHERE key = ?", (backup_key,)
            ).fetchone()
            if not backup or not isinstance(backup[0], (bytes, bytearray)):
                continue
            _updated, original = structured_clone_set_bool(
                snappy_decompress(bytes(backup[0])), "enableStyling", True
            )
            if original is None:
                continue
            current = conn.execute(
                "SELECT data FROM object_data WHERE key = ?", (settings_key,)
            ).fetchone()
            if not current or not isinstance(current[0], (bytes, bytearray)):
                continue
            updated, old = structured_clone_set_bool(
                snappy_decompress(bytes(current[0])), "enableStyling", bool(original)
            )
            if updated is None or old == bool(original):
                continue
            conn.execute(
                "UPDATE object_data SET data = ? WHERE key = ?",
                (snappy_compress(updated), settings_key),
            )
            conn.commit()
        except Exception:
            pass
        finally:
            if conn is not None:
                try:
                    conn.close()
                except Exception:
                    pass


def apply_zen_internet(glass, state, profiles=None):
    if profiles is None:
        profiles = zen_profile_dirs()
    if not profiles:
        return
    if glass == "off":
        saved = state.setdefault("zen_internet", {"profiles": {}})
        profs = saved.setdefault("profiles", {})
        for profile in profiles:
            keypath = str(profile)
            entry = profs.setdefault(keypath, {})
            if "disableTransparency" not in entry:
                old = zen_internet_get_bool(profile, "disableTransparency")
                if old is not None:
                    entry["disableTransparency"] = old
            _results, ok = zen_internet_set_bool(profile, "disableTransparency", True)
            if not ok and not entry:
                profs.pop(keypath, None)
            elif not ok and "disableTransparency" in entry and len(entry) == 1:
                # Keep the original so a retry on the next apply can restore it.
                pass
    else:
        saved = (state.get("zen_internet") or {}).get("profiles") or {}
        for profile in profiles:
            entry = saved.get(str(profile))
            if not entry:
                continue
            if "enableStyling" in entry:
                # Older Klass versions disabled the whole extension; restore it.
                _results, ok = zen_internet_set_bool(profile, "enableStyling", bool(entry["enableStyling"]))
                if ok:
                    entry.pop("enableStyling", None)
            if "disableTransparency" in entry:
                _results, ok = zen_internet_set_bool(profile, "disableTransparency", bool(entry["disableTransparency"]))
                if ok:
                    entry.pop("disableTransparency", None)
            if not entry:
                saved.pop(str(profile), None)
        if not saved:
            state.pop("zen_internet", None)


# ---- Yapfast -------------------------------------------------------------------------------------


_GLASS_TEMPLATE_CACHE = None


def load_glass_template():
    global _GLASS_TEMPLATE_CACHE
    if _GLASS_TEMPLATE_CACHE is not None:
        return _GLASS_TEMPLATE_CACHE
    for candidate in (Path(__file__).with_name("glass-yapfast-theme.json"), xdg_data() / "klass" / "glass-yapfast-theme.json"):
        try:
            with open(candidate, encoding="utf-8") as f:
                data = json.load(f)
            if data.get("custom_themes"):
                _GLASS_TEMPLATE_CACHE = data
                return data
        except Exception:
            pass
    _GLASS_TEMPLATE_CACHE = DEFAULT_GLASS_TEMPLATE
    return _GLASS_TEMPLATE_CACHE


def allocate_custom_id(customs):
    used = {t.get("id") for t in customs}
    n = 1
    while "custom:%d" % n in used:
        n += 1
    return "custom:%d" % n


YAPFAST_FOREGROUND_KEYS = {
    "accent-text", "on-accent", "text", "secondary", "muted", "faint", "link", "live", "loud",
    "danger", "danger-hover", "on-danger",
}


def enforce_contrast(colour, grounds, target=4.55):
    """Move a foreground towards black or white until it meets target contrast."""
    def worst(value):
        return min(contrast_ratio(value, ground) for ground in grounds)

    colour = clamp_rgb(colour)
    if worst(colour) >= target:
        return colour

    def towards(extreme):
        if worst(extreme) < target:
            return extreme
        lo, hi = 0.0, 1.0
        for _ in range(20):
            mid = (lo + hi) / 2.0
            if worst(mix(colour, extreme, mid)) >= target:
                hi = mid
            else:
                lo = mid
        return mix(colour, extreme, hi)

    dark = towards((0, 0, 0))
    light = towards((255, 255, 255))
    return dark if worst(dark) >= worst(light) else light


YAPFAST_TEXT_SURFACES = (
    "sidebar", "panel", "chat", "field", "raised", "menu", "composer", "code",
    "embed", "members", "account", "actions", "tooltip", "row-selected",
)


def push_luminance(colour, target, upward):
    extreme = (255, 255, 255) if upward else (0, 0, 0)
    lo, hi = 0.0, 1.0
    for _ in range(24):
        mid = (lo + hi) / 2.0
        rel = relative_luminance(mix(colour, extreme, mid))
        needs_more = rel < target if upward else rel > target
        if needs_more:
            lo = mid
        else:
            hi = mid
    return mix(colour, extreme, hi)


def _yapfast_contrast(colour, grounds, target, lighten):
    """Move a colour towards white or black just until it reads on every ground."""
    colour = clamp_rgb(colour)
    if not grounds:
        return colour
    if min(contrast_ratio(colour, ground) for ground in grounds) >= target:
        return colour
    extreme = (255, 255, 255) if lighten else (0, 0, 0)
    if min(contrast_ratio(extreme, ground) for ground in grounds) < target:
        return extreme
    lo, hi = 0.0, 1.0
    for _ in range(26):
        mid = (lo + hi) / 2.0
        if min(contrast_ratio(mix(colour, extreme, mid), ground) for ground in grounds) >= target:
            hi = mid
        else:
            lo = mid
    candidate = mix(colour, extreme, hi)
    for _ in range(12):
        if min(contrast_ratio(candidate, ground) for ground in grounds) >= target:
            break
        hi = min(1.0, hi + 0.01)
        candidate = mix(colour, extreme, hi)
    return candidate


def _yapfast_on_accent(accent, hover, active, dark):
    """Pick white or a dark ink tinted by the active hue, whichever reads better."""
    candidates = [
        (255, 255, 255),
        mix((18, 18, 20), active, 0.16),
    ]
    best = None
    best_score = -1.0
    for candidate in candidates:
        score = min(contrast_ratio(candidate, accent), contrast_ratio(candidate, hover))
        if candidate == (255, 255, 255) and score >= 4.7:
            score += 0.2
        if score > best_score:
            best_score = score
            best = candidate
    return best if best_score >= 4.55 else None


# Status indicators stay unthemed in every Yapfast variant and mode.
YAPFAST_STATUS_COLOURS = {
    "live": "#3ecf7e",
    "loud": "#ff8c42",
    "faint": "#8c8fa1",
}


def _yapfast_push_luminance(colour, target, upward, active):
    """Push a colour's relative luminance toward target with a hue-tinted extreme."""
    extreme = mix((255, 255, 255), active, 0.08) if upward else mix((0, 0, 0), active, 0.16)
    lo, hi = 0.0, 1.0
    for _ in range(26):
        mid = (lo + hi) / 2.0
        rel = relative_luminance(mix(colour, extreme, mid))
        needs_more = rel < target if upward else rel > target
        if needs_more:
            lo = mid
        else:
            hi = mid
    return mix(colour, extreme, hi)


def _yapfast_boost(colour, panel, target, lighten, active):
    """Raise a surface's separation from the main panel background."""
    panel_l = relative_luminance(panel)
    colour_l = relative_luminance(colour)
    if lighten:
        needed = target * (panel_l + 0.05) - 0.05
        if colour_l >= needed:
            return colour
        return _yapfast_push_luminance(colour, needed, True, active)
    needed = (panel_l + 0.05) / target - 0.05
    if colour_l <= needed:
        return colour
    return _yapfast_push_luminance(colour, max(0.0, needed), False, active)


def _yapfast_enhance_elements(colours, active, accent, light_side):
    """Make boxes, buttons, selected rows and outlines stand out from the panel."""
    panel = parse_hex(colours.get("panel"))
    if panel is None:
        return
    panel_l = relative_luminance(panel)

    def apply(key, target, mode="ground"):
        value = parse_hex(colours.get(key))
        if value is None:
            return
        if mode == "outline":
            extreme_light = mix((255, 255, 255), active, 0.08)
            lighten = panel_l <= 0.38 and contrast_ratio(extreme_light, panel) >= target
        elif panel_l > 0.38:
            lighten = False
        elif light_side:
            lighten = True
        else:
            # On the dark side of the blend keep the whole group on one side of
            # the mid-grey contrast dip: light boxes at the darkest levels,
            # darker boxes once the panel has risen a little.
            lighten = panel_l < 0.07
        colours[key] = rgb_hex(_yapfast_boost(value, panel, target, lighten, active))

    # Boxes, cards and input surfaces: lighter on the light side, contrasting
    # (and kept clear of the contrast dip) on the dark/mid side.
    for key, target in {
        "raised": 1.48,
        "field": 1.48,
        "menu": 1.48,
        "actions": 1.48,
        "composer": 1.48,
        "embed": 1.48,
        "tooltip": 1.48,
        "code": 1.42,
        "sunken": 1.35,
    }.items():
        apply(key, target, "ground")

    # Buttons and row washes.
    for key, target in {
        "button-default": 1.60,
        "button-default-hover": 1.85,
        "hover": 1.45,
        "row-hover": 1.42,
    }.items():
        apply(key, target, "ground")

    # Selected / active controls: accent-leaning, standing out from the panel.
    active_value = parse_hex(colours.get("active"))
    if active_value is not None:
        colours["active"] = rgb_hex(mix(active_value, accent, 0.35))
    row_selected = mix(panel, accent, 0.38)
    colours["row-selected"] = rgb_hex(row_selected)
    for key, target in (
        ("active", 1.65),
        ("row-selected", 1.65),
        ("accent-soft", 1.55),
    ):
        apply(key, target, "selected")

    # Outlines and borders: strongly separated from the panel in both directions.
    for key, target in {
        "line": 2.40,
        "outline": 2.40,
        "outline-chat": 2.40,
        "outline-field": 2.40,
        "edge": 3.00,
    }.items():
        apply(key, target, "outline")


def _yapfast_finalize_palette(theme, active, dark=None):
    """Fill derived surfaces and tinted, readable inks for a Yapfast palette."""
    raw_colours = theme.get("colours") if isinstance(theme, dict) else None
    colours = dict(raw_colours) if isinstance(raw_colours, dict) else {}
    if dark is None:
        dark = bool(theme.get("dark", True))

    accent = parse_hex(colours.get("accent")) or mix(active, (255, 255, 255), 0.55 if dark else 0.2)
    hover = parse_hex(colours.get("accent-hover")) or (
        mix(active, (255, 255, 255), 0.72) if dark else mix(accent, (255, 255, 255), 0.10)
    )
    on_accent = None
    for _ in range(80):
        on_accent = _yapfast_on_accent(accent, hover, active, dark)
        if on_accent is not None:
            break
        if dark:
            accent = mix(accent, (255, 255, 255), 0.04)
            hover = mix(hover, (255, 255, 255), 0.04)
        else:
            accent = mix(accent, (0, 0, 0), 0.04)
            hover = mix(accent, (255, 255, 255), 0.10)
    if on_accent is None:
        on_accent = (255, 255, 255)
    colours["accent"] = rgb_hex(accent)
    colours["accent-hover"] = rgb_hex(hover)
    colours["on-accent"] = rgb_hex(on_accent)

    for key, source_key in {
        "menu": "raised",
        "composer": "field",
        "code": "panel",
        "embed": "sidebar",
        "members": "chat",
        "account": "panel",
        "actions": "raised",
    }.items():
        value = parse_hex(colours.get(source_key))
        if value is not None:
            colours[key] = rgb_hex(value)

    _yapfast_enhance_elements(colours, active, accent, light_side=not dark)

    grounds = []
    for key in YAPFAST_TEXT_SURFACES:
        value = parse_hex(colours.get(key))
        if value is not None and value not in grounds:
            grounds.append(value)
    if not grounds:
        grounds = [LIGHT_BASE_SURFACE]
    colours["overlay"] = "#000000" if not dark else "#ffffff"

    dark_worst = min(contrast_ratio((0, 0, 0), ground) for ground in grounds)
    light_worst = min(contrast_ratio((255, 255, 255), ground) for ground in grounds)
    lighten = light_worst > dark_worst
    extreme = (255, 255, 255) if lighten else (0, 0, 0)
    feasible = min(contrast_ratio(extreme, ground) for ground in grounds)

    def readable(colour, requested):
        target = min(requested, feasible * 0.96)
        if target < 4.52:
            target = min(4.52, feasible - 0.02)
        return rgb_hex(_yapfast_contrast(colour, grounds, target, lighten))

    if lighten:
        # Subtly hue-tinted light inks for dark surfaces / glass.
        text = readable(mix((246, 243, 238), active, 0.18), 6.2)
        secondary = readable(mix((214, 208, 198), active, 0.16), 5.8)
        muted = readable(mix((188, 180, 168), active, 0.20), 5.1)
        link = readable(mix((143, 199, 255), active, 0.04), 4.9)
    else:
        # Tinted dark inks (warm dark brown for #b07200), darkened as much as
        # the surfaces' contrast allows.
        text = readable(mix((14, 14, 16), active, 0.32), 7.0)
        secondary = readable(mix((54, 48, 40), active, 0.24), 5.6)
        muted = readable(mix((88, 80, 68), active, 0.20), 5.0)
        link = readable(mix((31, 95, 168), active, 0.05), 4.9)
    accent_text = readable(accent, 5.0)
    colours["text"] = text
    colours["secondary"] = secondary
    colours["muted"] = muted
    colours["link"] = link
    colours["accent-text"] = accent_text
    colours.update(YAPFAST_STATUS_COLOURS)
    colours["on-tooltip"] = text
    colours["row-selected-text"] = text
    colours["mention-chip"] = text
    for key in ("danger", "danger-hover", "on-danger"):
        colours.pop(key, None)
    theme["colours"] = colours
    return theme


def blend_opaque_yapfast_theme(dark_theme, light_theme, amount, active=None):
    """Blend dark and light endpoints linearly, preserving the old main colours."""
    out = copy.deepcopy(dark_theme)
    dark_colours = dark_theme.get("colours") or {}
    light_colours = light_theme.get("colours") or {}
    backgrounds = {}
    pending = {}
    for key in list(dict.fromkeys(list(dark_colours) + list(light_colours))):
        dark_value = parse_hex(dark_colours.get(key))
        light_value = parse_hex(light_colours.get(key))
        if dark_value is None and light_value is None:
            value = light_colours.get(key, dark_colours.get(key)) if amount >= 0.5 else dark_colours.get(key, light_colours.get(key))
            if value is not None:
                backgrounds[key] = value
            continue
        if dark_value is None:
            dark_value = light_value
        if light_value is None:
            light_value = dark_value
        if key in YAPFAST_FOREGROUND_KEYS:
            pending[key] = (dark_value, light_value)
        else:
            backgrounds[key] = rgb_hex(mix(dark_value, light_value, amount))
    derived_surfaces = {
        "menu": "raised",
        "composer": "field",
        "code": "panel",
        "embed": "sidebar",
        "members": "chat",
        "account": "panel",
        "actions": "raised",
    }
    for key, source_key in derived_surfaces.items():
        if parse_hex(backgrounds.get(key)) is None:
            value = parse_hex(backgrounds.get(source_key)) or parse_hex(backgrounds.get("panel"))
            if value is not None:
                backgrounds[key] = rgb_hex(value)
    light_side = amount >= 0.5
    # Keep every text ground on one side of the mid-grey contrast dip so a
    # single ink can meet 4.5:1 at every intermediate lightness.
    for key in YAPFAST_TEXT_SURFACES:
        value = parse_hex(backgrounds.get(key))
        if value is None:
            continue
        if light_side and relative_luminance(value) < 0.19:
            value = push_luminance(value, 0.19, True)
        elif not light_side and relative_luminance(value) > 0.17:
            value = push_luminance(value, 0.17, False)
        backgrounds[key] = rgb_hex(value)
    colours = dict(backgrounds)
    if active is None:
        grounds = list(dict.fromkeys(
            v for v in (parse_hex(colours.get(k)) for k in YAPFAST_TEXT_SURFACES) if v is not None
        )) or [LIGHT_BASE_SURFACE]
        for key, (dark_value, light_value) in pending.items():
            if key in YAPFAST_STATUS_COLOURS:
                colours[key] = YAPFAST_STATUS_COLOURS[key]
                continue
            if key == "on-accent":
                accent = parse_hex(colours.get("accent")) or grounds[0]
                colours[key] = rgb_hex(enforce_contrast((16, 18, 22), [accent]))
                continue
            def worst(value):
                return min(contrast_ratio(value, ground) for ground in grounds)
            chosen = light_value if worst(light_value) >= worst(dark_value) else dark_value
            colours[key] = rgb_hex(enforce_contrast(chosen, grounds))
    out["colours"] = colours
    out["dark"] = not light_side
    out["base"] = dark_theme.get("base") if not light_side else (light_theme.get("base") or "catppuccin-latte")
    out["name"] = "Klass Opaque"
    if active is not None:
        _yapfast_finalize_palette(out, active, dark=not light_side)
    return out


def _make_opaque_yapfast_endpoint(glass_theme, active, theme_id, dark, tint_scale=1.0):
    theme = copy.deepcopy(glass_theme)
    theme["id"] = theme_id
    colours = dict(theme.get("colours") or {})
    if dark:
        amounts = {
            "panel": 0.18,
            "rail": 0.16,
            "sidebar": 0.17,
            "chat": 0.19,
            "stage": 0.19,
            "sunken": 0.14,
            "button-default": 0.20,
            "button-default-hover": 0.25,
            "active": 0.24,
            "field": 0.22,
            "hover": 0.28,
            "row-hover": 0.27,
            "accent-soft": 0.32,
            "raised": 0.25,
            "line": 0.32,
            "outline": 0.32,
            "outline-chat": 0.32,
            "outline-field": 0.32,
            "tooltip": 0.12,
            "shimmer": 0.10,
            "reply-spine": 0.22,
            "avatar": 0.18,
        }
        for key, amount in amounts.items():
            base = parse_hex(colours.get(key))
            if base is not None:
                colours[key] = rgb_hex(mix(base, active, min(0.85, amount * tint_scale)))
        colours["accent"] = rgb_hex(mix(active, (255, 255, 255), 0.55))
        colours["accent-hover"] = rgb_hex(mix(active, (255, 255, 255), 0.72))
        colours.pop("row-selected", None)
        theme["base"] = "yap"
        theme["dark"] = True
        theme["name"] = "Klass Opaque"
    else:
        for key, amount in LIGHT_YAPFAST_SURFACES.items():
            colours[key] = rgb_hex(mix((255, 255, 255), active, min(0.85, amount * tint_scale)))
        colours["accent"] = rgb_hex(mix(active, (16, 18, 22), 0.18))
        colours["accent-hover"] = rgb_hex(mix(mix(active, (16, 18, 22), 0.18), (255, 255, 255), 0.10))
        colours["overlay"] = "#000000"
        colours.pop("row-selected", None)
        theme["base"] = "catppuccin-latte"
        theme["dark"] = False
        theme["name"] = "Klass Opaque"
    theme["colours"] = colours
    return _yapfast_finalize_palette(theme, active, dark=dark)


def make_opaque_yapfast_theme(glass_theme, active, theme_id, light=False, lightness=None):
    level = resolve_lightness(light, lightness)
    if level <= 0:
        return _make_opaque_yapfast_endpoint(glass_theme, active, theme_id, dark=True)
    if level >= 100:
        return _make_opaque_yapfast_endpoint(glass_theme, active, theme_id, dark=False)
    dark_theme = _make_opaque_yapfast_endpoint(glass_theme, active, theme_id, dark=True)
    light_theme = _make_opaque_yapfast_endpoint(glass_theme, active, theme_id, dark=False)
    return blend_opaque_yapfast_theme(dark_theme, light_theme, level / 100.0, active=active)


def make_glass_yapfast_theme(glass_theme, active, inactive, theme_id):
    theme = copy.deepcopy(glass_theme)
    theme["id"] = theme_id
    theme["name"] = "Klass Live"
    colours = dict(theme.get("colours") or {})
    if active and any(active):
        amounts = {
            "panel": 0.07,
            "rail": 0.065,
            "sidebar": 0.07,
            "chat": 0.075,
            "stage": 0.075,
            "sunken": 0.055,
            "button-default": 0.08,
            "button-default-hover": 0.11,
            "active": 0.11,
            "field": 0.10,
            "hover": 0.12,
            "row-hover": 0.115,
            "accent-soft": 0.22,
            "raised": 0.11,
            "line": 0.22,
            "outline": 0.22,
            "outline-chat": 0.22,
            "outline-field": 0.22,
            "shimmer": 0.08,
            "reply-spine": 0.18,
            "tooltip": 0.08,
        }
        for key, amount in amounts.items():
            base = parse_hex(colours.get(key))
            if base is not None:
                colours[key] = rgb_hex(mix(base, active, amount))
        accent = mix(active, (255, 255, 255), 0.42)
        colours["accent"] = rgb_hex(accent)
        colours["accent-hover"] = rgb_hex(mix(active, (255, 255, 255), 0.66))
    theme["colours"] = colours
    theme["dark"] = True
    return _yapfast_finalize_palette(theme, active if active else (0, 0, 0), dark=True)


def write_yapfast_live_theme(data_root, glass, active, inactive=None, light=False, lightness=None):
    """Write the --theme-dev package Yapfast polls (palette + window layer)."""
    template = load_glass_template()
    base = copy.deepcopy(template["custom_themes"][0])
    if glass == "off":
        theme = make_opaque_yapfast_theme(base, active, "live", lightness=resolve_lightness(light, lightness))
        amount = 0
    else:
        theme = make_glass_yapfast_theme(base, active, inactive, "live")
        amount = 80
    theme["name"] = "Klass Live"
    theme["id"] = "live"
    theme["folder"] = "themes/klass/live"
    rel = "themes/klass/live"
    dest_dir = data_root / rel
    files = yapfast_package_files(theme, amount)
    pending = []
    for rel_file, data in files:
        dest = dest_dir / rel_file
        if rel_file == "LICENSE":
            if not dest.exists():
                pending.append((rel_file, data))
            continue
        try:
            if dest.read_bytes() == data:
                continue
        except OSError:
            pass
        pending.append((rel_file, data))
    if not pending:
        return
    data_root.mkdir(parents=True, exist_ok=True)
    stage_root = Path(tempfile.mkdtemp(prefix=".live-stage-", dir=str(data_root)))
    try:
        staged = stage_root / "pkg"
        pending_names = set()
        for rel_file, data in pending:
            path = staged / rel_file
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(data)
            pending_names.add(rel_file)
        dest_dir.mkdir(parents=True, exist_ok=True)
        # Move assets first, theme.json last, all from a private staging folder
        # so the dev watcher never sees a temporary/partial package.
        for rel_file, _data in sorted(pending, key=lambda item: item[0]):
            if rel_file == "theme.json":
                continue
            dest = dest_dir / rel_file
            dest.parent.mkdir(parents=True, exist_ok=True)
            os.replace(staged / rel_file, dest)
        if "theme.json" in pending_names:
            os.replace(staged / "theme.json", dest_dir / "theme.json")
    finally:
        shutil.rmtree(stage_root, ignore_errors=True)


def yapfast_live_theme_path():
    return xdg_data() / "yapfast" / "themes" / "klass" / "live"


def yapfast_desktop_exec_with_theme_dev(exec_value, theme_dev_quoted):
    pattern = re.compile(r"--theme-dev(?:\s+|=)(?:\"[^\"]*\"|'[^']*'|[^\s]+)")
    if pattern.search(exec_value):
        return pattern.sub(lambda _m: "--theme-dev " + theme_dev_quoted, exec_value, count=1)
    insert = None
    for pat in (r"\s+--open-link(?=\s|$)", r"\s+%[uU](?=\s|$)"):
        match = re.search(pat, exec_value)
        if match:
            insert = match.start()
            break
    if insert is None:
        return exec_value.rstrip() + " --theme-dev " + theme_dev_quoted
    return exec_value[:insert] + " --theme-dev " + theme_dev_quoted + exec_value[insert:]


def ensure_yapfast_theme_dev():
    """Keep launch and autostart entries pointing Yapfast at the live theme package.

    Yapfast may write its own autostart entry without the flag, and its installer writes a
    launcher without it; patching both here keeps live theme updates working after either
    happens. Paths are absolute because Desktop Entry Exec does not expand shell variables.
    """
    target = str(yapfast_live_theme_path().resolve())
    quoted = '"%s"' % target.replace("\\", "\\\\").replace('"', '\\"')
    changed = False
    for path in (xdg_data() / "applications" / "io.github.yapfast.Yapfast.desktop",
                 xdg_config() / "autostart" / "io.github.yapfast.Yapfast.desktop"):
        lines = read_lines(path)
        if not lines:
            continue
        exec_value = ini_get_lines(lines, "Desktop Entry", "Exec")
        if not exec_value:
            continue
        updated = yapfast_desktop_exec_with_theme_dev(exec_value, quoted)
        if updated == exec_value:
            continue
        ini_set_lines(lines, "Desktop Entry", "Exec", updated)
        if write_if_changed(path, lines):
            changed = True
    return changed


def yapfast_layout_path():
    return xdg_data() / "yapfast" / "layout.json"


def yapfast_slug(text):
    slug = re.sub(r"[^a-z0-9]+", "-", str(text).lower()).strip("-")
    return slug or "theme"


def yapfast_window_layer(amount):
    return {
        "see_through": int(amount),
        "look": "clear",
        "frost": 40,
        "edges": True,
        "grain": True,
        "each_pane": True,
    }


def _solid_png(colour_hex, fallback=(18, 19, 22), side=16):
    text = str(colour_hex or "").strip().lstrip("#")
    if len(text) == 8:
        text = text[2:]
    if len(text) == 3:
        text = "".join(ch * 2 for ch in text)
    try:
        rgb = bytes(int(text[i : i + 2], 16) for i in (0, 2, 4)) if len(text) == 6 else bytes(fallback)
    except ValueError:
        rgb = bytes(fallback)
    row = b"\x00" + (rgb + b"\xff") * side
    raw = row * side

    def chunk(tag, data):
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)

    return (
        b"\x89PNG\r\n\x1a\n"
        + chunk(b"IHDR", struct.pack(">IIBBBBB", side, side, 8, 6, 0, 0, 0))
        + chunk(b"IDAT", zlib.compress(raw, 9))
        + chunk(b"IEND", b"")
    )


def _write_bytes_if_changed(path, data):
    path = Path(path)
    try:
        if path.read_bytes() == data:
            return False
    except OSError:
        pass
    wait = time.monotonic() + 1.0
    while True:
        try:
            _atomic_write_bytes(path, data)
            break
        except OSError:
            if time.monotonic() >= wait:
                raise
            time.sleep(0.05)
    return True


YAPFAST_LICENSE_TEXT = (
    "This theme is released under CC0-1.0 (https://creativecommons.org/publicdomain/zero/1.0/).\n"
)


def yapfast_package_files(theme, window):
    """Build the files of a Yapfast theme package in memory."""
    name = theme.get("name") or "Theme"
    dark = bool(theme.get("dark", True))
    colour_map = copy.deepcopy(theme.get("colours") or {})
    for locked in ("danger", "danger-hover", "on-danger"):
        colour_map.pop(locked, None)
    colour_map.update(YAPFAST_STATUS_COLOURS)
    outline = colour_map.get("line") or colour_map.get("outline") or "#3a3b42"
    panel = colour_map.get("panel") or "#121316"
    sidebar = colour_map.get("sidebar") or "#17181c"
    see_through = int(window or 0) > 0
    # A package with only colours makes Yapfast's profile, account and docked
    # profile-pane overlays use the faded window colours. In the opaque theme,
    # solid art under those floating surfaces keeps them opaque; in the glass
    # theme they stay unfilled so the account card and profile pane use the
    # faded see-through ground instead of an opaque slab. Raised cards keep
    # their solid art in both.
    surfaces = {
        "card": {"image": "art/sidebar.png", "fit": "cover"},
    }
    if see_through:
        # Yapfast draws a packaged composer's outer ground solid (`risen`)
        # because Composer is not in its window-pane list. A fully transparent
        # art layer marks the surface decorated so that outer slab is skipped,
        # leaving composer_box's own ground (faded by see-through) in charge.
        surfaces["composer"] = {
            "image": "art/panel.png",
            "fit": "cover",
            "opacity": 0,
        }
    else:
        surfaces["account"] = {"image": "art/panel.png", "fit": "cover"}
        surfaces["profile-pane"] = {"image": "art/panel.png", "fit": "cover"}
    manifest = {
        "art": {
            "surfaces": surfaces,
        },
        "authors": [],
        "description": "%s, a colour theme made for Yapfast." % name,
        "id": "local.klass." + yapfast_slug(name),
        "license": "CC0-1.0",
        "name": name,
        "preview": [],
        "shape": {
            "borders": {
                "panes": {"style": "solid", "width": 2, "colour": outline},
            },
            "outline_width": 2,
            "card": {"border": 2, "border_colour": outline},
            "button": {"border": 2, "border_colour": outline},
            "field": {"border": 1, "border_colour": outline},
            "composer": {"border": 1, "border_colour": outline},
            "menu": {"border": 1, "border_colour": outline},
            "tooltip": {"border": 1, "border_colour": outline},
            "actions": {"border": 1, "border_colour": outline},
            "code": {"border": 1, "border_colour": outline},
            "embed": {"border": 1, "border_colour": outline},
            "dialog": {"border": 1, "border_colour": outline},
            "toast": {"border": 1, "border_colour": outline},
            "picker": {"border": 1, "border_colour": outline},
            "popout": {"border": 1, "border_colour": outline},
            "scrollbar": {"width": 6, "hover_width": 9},
        },
        "source": "",
        "theme_api": 1,
        "variants": {
            ("dark" if dark else "light"): {
                "base": theme.get("base") or "yap",
                "colours": colour_map,
            }
        },
        "version": "1.0.0",
        "window": yapfast_window_layer(window),
    }
    text = json.dumps(manifest, indent=2, ensure_ascii=False) + "\n"
    return [
        ("art/panel.png", _solid_png(panel)),
        ("art/sidebar.png", _solid_png(sidebar)),
        ("theme.json", text.encode("utf-8")),
        ("LICENSE", YAPFAST_LICENSE_TEXT.encode("utf-8")),
    ]


def write_yapfast_theme_package(root, folder_rel, theme, window):
    folder = root / folder_rel
    changed = False
    for rel_file, data in yapfast_package_files(theme, window):
        path = folder / rel_file
        if rel_file == "LICENSE":
            if not path.exists():
                _atomic_write_bytes(path, data, default_mode=0o644)
                changed = True
            continue
        changed |= _write_bytes_if_changed(path, data)
    return changed


def read_yapfast_layout():
    path = yapfast_layout_path()
    if not path.exists():
        return None
    try:
        with open(path, encoding="utf-8") as f:
            data = json.load(f)
        return data if isinstance(data, dict) else None
    except Exception:
        return None


def yapfast_transform(layout, glass, active, state, light=False, lightness=None):
    layout = copy.deepcopy(layout)
    customs = layout.setdefault("custom_themes", [])
    if not isinstance(customs, list):
        customs = []
        layout["custom_themes"] = customs
    saved = state.get("yapfast")
    if not isinstance(saved, dict):
        saved = {}
    data_root = xdg_data() / "yapfast"

    glass_id = saved.get("glass_id")
    opaque_id_saved = saved.get("opaque_id")

    def legacy_glass(theme):
        # installs before the rename stored the glass theme in this folder
        return theme.get("folder") == "themes/klass/glassd"

    glass_theme = None
    if glass_id:
        glass_theme = next((t for t in customs if isinstance(t, dict) and t.get("id") == glass_id), None)
    if glass_theme is None:
        glass_theme = next((t for t in customs if isinstance(t, dict) and legacy_glass(t)), None)
    if glass_theme is None:
        glass_theme = next((t for t in customs if isinstance(t, dict) and t.get("name") == "Klass"), None)
    if glass_theme is None:
        template = load_glass_template()
        glass_theme = copy.deepcopy(template["custom_themes"][0])
        glass_theme["id"] = allocate_custom_id(customs)
        customs.append(glass_theme)
    glass_theme["name"] = "Klass"
    glass_theme["folder"] = "themes/klass/klass"
    if not isinstance(glass_theme.get("colours"), dict):
        glass_theme["colours"] = {}
    glass_colours = glass_theme["colours"]
    glass_colours.update(YAPFAST_STATUS_COLOURS)
    glass_changed = write_yapfast_theme_package(data_root, glass_theme["folder"], glass_theme, 80)
    if data_root.joinpath("themes/klass/glassd").is_dir():
        shutil.rmtree(data_root / "themes/klass/glassd", ignore_errors=True)

    opaque = None
    if opaque_id_saved:
        opaque = next((t for t in customs if isinstance(t, dict) and t.get("id") == opaque_id_saved), None)
    if opaque is None:
        opaque = next(
            (
                t
                for t in customs
                if isinstance(t, dict) and t is not glass_theme
                and (t.get("name") in ("Klass Opaque", "Klass") or t.get("folder") == "themes/klass/klass-opaque")
            ),
            None,
        )
    opaque_added = False
    opaque_changed = False
    if opaque is None:
        opaque_id = allocate_custom_id(customs)
        opaque = make_opaque_yapfast_theme(glass_theme, active, opaque_id, lightness=resolve_lightness(light, lightness))
        customs.append(opaque)
        opaque_added = True
    else:
        opaque_id = opaque.get("id") or allocate_custom_id(customs)
    opaque["name"] = "Klass Opaque"
    opaque["folder"] = "themes/klass/klass-opaque"
    if glass == "off" or opaque_added:
        index = customs.index(opaque)
        opaque = make_opaque_yapfast_theme(glass_theme, active, opaque_id, lightness=resolve_lightness(light, lightness))
        opaque["name"] = "Klass Opaque"
        opaque["folder"] = "themes/klass/klass-opaque"
        customs[index] = opaque
        opaque_changed = write_yapfast_theme_package(data_root, opaque["folder"], opaque, 0)
    elif not (data_root / opaque["folder"] / "theme.json").is_file():
        # First migration while Glass is already on: write the hidden package
        # from its stored colours without changing them or restarting Yapfast.
        opaque_changed = write_yapfast_theme_package(data_root, opaque["folder"], opaque, 0)
    # While Glass is on the Klass theme is static; the hidden opaque theme
    # keeps its existing colours until Glass is switched off (when it is
    # rebuilt from the current Klass tint). That avoids rewriting layout or
    # restarting Yapfast on ordinary tint/mode changes with Glass enabled.

    if glass == "off":
        if not isinstance(layout.get("see_through"), dict):
            layout["see_through"] = {}
        if not isinstance(state.get("yapfast"), dict):
            state["yapfast"] = {}
        saved_state = state["yapfast"]
        if "theme" not in saved_state:
            saved_state["theme"] = layout.get("theme")
            saved_state["see_through"] = copy.deepcopy(layout.get("see_through") or {})
            template = load_glass_template()
            if not layout.get("see_through"):
                saved_state["see_through"] = copy.deepcopy(template.get("see_through") or {})
        saved_state["glass_id"] = glass_theme["id"]
        saved_state["opaque_id"] = opaque_id
        layout["theme"] = opaque_id
        see = copy.deepcopy(layout.get("see_through") or {})
        see["follow_theme"] = True
        # Keep the fallback at 0 too: while Yapfast restores the saved session
        # it first shows its stock (protected) screen, then switches to Klass;
        # starting from an already solid setting avoids a transparent window
        # being left behind for the opaque theme.
        see["amount"] = 0
        layout["see_through"] = see
    else:
        saved_state = state.get("yapfast")
        if isinstance(saved_state, dict) and saved_state:
            if layout.get("theme") == opaque_id:
                if saved_state.get("theme") is None:
                    layout.pop("theme", None)
                else:
                    layout["theme"] = saved_state.get("theme")
            saved_see = saved_state.get("see_through")
            if not isinstance(saved_see, dict):
                saved_see = {}
            if not isinstance(layout.get("see_through"), dict):
                layout["see_through"] = {}
            see = copy.deepcopy(layout["see_through"])
            for key, value in saved_see.items():
                see[key] = copy.deepcopy(value)
            state.pop("yapfast", None)
        else:
            if layout.get("theme") in (opaque_id, None):
                layout["theme"] = glass_theme["id"]
            if not isinstance(layout.get("see_through"), dict):
                layout["see_through"] = {}
            see = copy.deepcopy(layout["see_through"])
        # Yapfast opens its window while the stock protected screen is up
        # (the saved session is still loading) and then switches to the chosen
        # theme without recreating the window. Keeping the fallback at 80%
        # makes that initial surface transparent, while the Klass theme
        # still carries 80 and Klass Opaque carries 0 in its own window layer.
        see["follow_theme"] = True
        see["amount"] = 80
        layout["see_through"] = see
    changes = {
        "glass": glass_changed,
        "glass_id": glass_theme["id"],
        "opaque": opaque_changed,
        "opaque_added": opaque_added,
        "opaque_id": opaque_id,
    }
    return layout, changes


def yapfast_save_layout(layout):
    _write_text_atomic(yapfast_layout_path(),
                       json.dumps(layout, separators=(",", ":"), ensure_ascii=False))


def apply_yapfast(glass, active, state, restart=True, inactive=None, light=False, lightness=None):
    _ = restart
    data_root = xdg_data() / "yapfast"
    level = resolve_lightness(light, lightness)
    try:
        write_yapfast_live_theme(data_root, glass, active, inactive, lightness=level)
    except Exception as exc:
        print("yapfast live theme: %s" % exc, file=sys.stderr)
    try:
        ensure_yapfast_theme_dev()
    except Exception as exc:
        print("yapfast --theme-dev launcher: %s" % exc, file=sys.stderr)
    layout = read_yapfast_layout()
    if layout is None:
        return
    after, _changes = yapfast_transform(layout, glass, active, state, lightness=level)
    # Never force Yapfast to restart: update its layout so the next start shows
    # the new theme, and let the settings page remind the user if a restart helps.
    if after != layout:
        yapfast_save_layout(after)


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
    """The opaque Steam/Zen palette at a 0..100 lightness slider value."""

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


def apply_glass(glass, active, inactive, desktop_theme, restart_yapfast, light=False, lightness=None,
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
        ("zen", apply_zen, (glass, state),
         {"active": active, "inactive": inactive, "light": light, "lightness": level}),
        ("gtk", apply_gtk, (glass, active, inactive), {"light": light, "lightness": level}),
        ("yapfast", apply_yapfast, (glass, active, state),
         {"restart": restart_yapfast, "inactive": inactive, "lightness": level}),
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
    reset_zen_all(state)
    apply_yapfast("on", (0, 0, 0), state, restart=False)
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
        parser.add_argument("--no-restart-yapfast", action="store_true")
        parser.add_argument("--restore-all", action="store_true")
        parser.add_argument("--sync-zen", action="store_true",
                            help="apply or reset the Zen integration from the extension enabled state")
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
        if args.sync_zen:
            state = load_state()
            sync_zen_extension_state(state)
            save_state(state)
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
        apply_glass(args.glass, active, inactive, args.desktop_theme, not args.no_restart_yapfast,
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
