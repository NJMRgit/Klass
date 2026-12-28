#!/usr/bin/env python3
"""Native messaging bridge for the Klass Zen browser extension.

Provides:
  * the active Klass palette (derived from the live KWin/Klass colours), and
  * the transparency state, kept in sync with the active Klass theme's Glass switch.

The bridge speaks Firefox's native-messaging protocol on stdin/stdout and runs
until the browser closes the port.
"""

import json
import os
import queue
import struct
import sys
import threading
import time
from pathlib import Path

CONFIG_HOME = Path(os.environ.get("XDG_CONFIG_HOME") or (Path.home() / ".config"))
STATE_HOME = Path(os.environ.get("XDG_STATE_HOME") or (Path.home() / ".local" / "state"))

KWINRC = CONFIG_HOME / "kwinrc"
KLASS_SCHEDULE = STATE_HOME / "klass" / "schedule"
LEGACY_KLASS_SCHEDULE = Path.home() / ".klass-schedule"
STATE_FILE = STATE_HOME / "klass" / "zen-transparency"
ENABLED_FILE = STATE_HOME / "klass" / "zen-enabled"

BASE_SURFACE = (35, 35, 35)
DARK_BASE = (16, 16, 18)
WHITE = (255, 255, 255)
BLACK = (0, 0, 0)
FRONT = (242, 242, 238)
DIM = (170, 178, 188)
DARK_SELECTION_FG = (12, 12, 14)
LIGHT_SELECTION_FG = (248, 248, 246)
FALLBACK_ACTIVE = (73, 205, 255)
FALLBACK_INACTIVE = (82, 166, 197)


def clamp_rgb(values):
    return tuple(max(0, min(255, int(round(v)))) for v in list(values)[:3])


def mix(a, b, amount):
    amount = max(0.0, min(1.0, float(amount)))
    return clamp_rgb(a[i] * (1.0 - amount) + b[i] * amount for i in range(3))


def luminance(rgb):
    return (0.2126 * rgb[0] + 0.7152 * rgb[1] + 0.0722 * rgb[2]) / 255.0


def rgb_hex(rgb):
    r, g, b = clamp_rgb(rgb)
    return "#%02x%02x%02x" % (r, g, b)


def decode_kconfig(value):
    out = []
    i = 0
    while i < len(value):
        if value[i] == "\\" and i + 1 < len(value):
            nxt = value[i + 1]
            mapping = {"n": "\n", "t": "\t", "r": "\r", "\\": "\\", "s": " ", ",": ","}
            out.append(mapping.get(nxt, nxt))
            i += 2
        else:
            out.append(value[i])
            i += 1
    return "".join(out)


def parse_kconfig(path, wanted=None):
    groups = {}
    try:
        text = Path(path).read_text(encoding="utf-8")
    except OSError:
        return groups
    current = None
    for raw in text.splitlines():
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        if line.startswith("[") and line.endswith("]"):
            name = line[1:-1]
            current = groups.setdefault(name, {})
            continue
        if current is None or "=" not in raw:
            continue
        key, value = raw.split("=", 1)
        key = key.strip()
        if wanted is not None and key not in wanted:
            continue
        current[key] = decode_kconfig(value.strip())
    return groups


def parse_color(text):
    text = str(text or "").strip()
    if not text:
        return None
    parts = [part.strip() for part in text.split(",")]
    if len(parts) >= 3:
        try:
            r, g, b = [int(round(float(x))) for x in parts[:3]]
            a = int(round(float(parts[3]))) if len(parts) >= 4 else 255
            return (max(0, min(255, r)), max(0, min(255, g)), max(0, min(255, b)), max(0, min(255, a)))
        except Exception:
            return None
    h = text.lstrip("#")
    if len(h) == 8:
        try:
            # Klass writes tint colours as #AARRGGBB.
            a = int(h[0:2], 16)
            r, g, b = int(h[2:4], 16), int(h[4:6], 16), int(h[6:8], 16)
            return (r, g, b, a)
        except Exception:
            return None
    if len(h) == 6:
        try:
            return (int(h[0:2], 16), int(h[2:4], 16), int(h[4:6], 16), 255)
        except Exception:
            return None
    return None


def current_mode():
    for path in (KLASS_SCHEDULE, LEGACY_KLASS_SCHEDULE):
        try:
            for line in path.read_text(encoding="utf-8").splitlines():
                if line.startswith("_MODE="):
                    return line.split("=", 1)[1].strip().strip('"').strip("'").lower()
        except OSError:
            continue
    return ""


def read_theme_colors():
    wanted = {
        "Effect-blurplus": {"TintColor"},
        "Round-Corners": {
            "OutlineColor",
            "InactiveOutlineColor",
            "ShadowColor",
            "InactiveShadowColor",
        },
    }
    cfg = parse_kconfig(KWINRC)
    corner = cfg.get("Round-Corners", {})
    blur = cfg.get("Effect-blurplus", {})
    active = parse_color(corner.get("OutlineColor"))
    if active is None:
        active = parse_color(corner.get("ShadowColor"))
    if active is None:
        active = parse_color(blur.get("TintColor"))
    inactive = parse_color(corner.get("InactiveOutlineColor"))
    if inactive is None:
        inactive = parse_color(corner.get("InactiveShadowColor"))
    if active is None:
        active = FALLBACK_ACTIVE + (255,)
    if inactive is None:
        inactive = FALLBACK_INACTIVE + (255,)
    return active[:3], inactive[:3]


def relative_luminance(c):
    def channel(value):
        value = max(0.0, min(1.0, value / 255.0))
        if value <= 0.03928:
            return value / 12.92
        return ((value + 0.055) / 1.055) ** 2.4
    return 0.2126 * channel(c[0]) + 0.7152 * channel(c[1]) + 0.0722 * channel(c[2])


def contrast_ratio(a, b):
    la, lb = relative_luminance(a), relative_luminance(b)
    return (max(la, lb) + 0.05) / (min(la, lb) + 0.05)


def with_luminance(color, target):
    """Return ``color`` moved toward black/white to reach a relative luminance."""
    color = clamp_rgb(color)
    target = max(0.0, min(1.0, float(target)))
    current = relative_luminance(color)
    if abs(current - target) < 1e-9:
        return color
    darken = target < current
    toward = BLACK if darken else WHITE
    lo, hi = 0.0, 1.0
    for _ in range(28):
        mid = (lo + hi) / 2.0
        candidate = mix(color, toward, mid)
        lum = relative_luminance(candidate)
        if (darken and lum > target) or (not darken and lum < target):
            lo = mid
        else:
            hi = mid
    return mix(color, toward, hi)


def min_contrast(color, grounds):
    return min(contrast_ratio(color, ground) for ground in grounds)


def ensure_contrast(color, grounds, target, brighten):
    """Move ``color`` toward white (brighten) or black until every ground passes."""
    color = clamp_rgb(color)
    if min_contrast(color, grounds) >= target:
        return color
    toward = WHITE if brighten else BLACK
    lo, hi = 0.0, 1.0
    for _ in range(28):
        mid = (lo + hi) / 2.0
        candidate = mix(color, toward, mid)
        if min_contrast(candidate, grounds) >= target:
            hi = mid
        else:
            lo = mid
    return mix(color, toward, hi)


def pick_foreground(dark_value, light_value, grounds):
    def worst(value):
        return min(contrast_ratio(value, ground) for ground in grounds)

    return dark_value if worst(dark_value) >= worst(light_value) else light_value


def readable_on_light(c, target_luminance=0.36):
    """Scale a colour down until it is readable on a light surface."""
    current = luminance(c)
    if current <= target_luminance or current <= 0.0:
        return clamp_rgb(c)
    factor = target_luminance / current
    return clamp_rgb(x * factor for x in c)


def old_base_layers(active, inactive, light):
    """Original dark/light background and foreground formulas (pre-palette rewrite)."""
    if light:
        layers = {
            "bg": mix(WHITE, active, 0.47),
            "surface": mix(WHITE, active, 0.42),
            "raised": mix(WHITE, active, 0.31),
            "border": mix(WHITE, active, 0.70),
        }
        fg = {
            "text": mix((24, 26, 30), active, 0.04),
            "textDim": mix((72, 78, 88), active, 0.05),
        }
        link = readable_on_light(mix(active, BLACK, 0.30), 0.30)
        fg["link"] = link
        fg["linkHover"] = readable_on_light(mix(link, BLACK, 0.15), 0.26)
        fg["linkVisited"] = mix(link, (126, 90, 180), 0.30)
    else:
        layers = {
            "bg": mix(BASE_SURFACE, active, 0.18),
            "surface": mix(BASE_SURFACE, active, 0.26),
            "raised": mix(BASE_SURFACE, active, 0.34),
            "border": mix(BASE_SURFACE, active, 0.46),
        }
        fg = {
            "text": mix(FRONT, active, 0.05),
            "textDim": mix(DIM, active, 0.16),
        }
        link = mix(active, WHITE, 0.48)
        fg["link"] = link
        fg["linkHover"] = mix(active, WHITE, 0.72)
        fg["linkVisited"] = mix(link, (196, 170, 232), 0.35)
    return layers, fg


def best_extreme(grounds):
    """Pick pure black or white, whichever has the stronger worst-case contrast."""
    dark = min_contrast(BLACK, grounds)
    light = min_contrast(WHITE, grounds)
    if dark >= light:
        return BLACK, dark
    return WHITE, light


def ensure_best(base, grounds, target):
    """Move a foreground toward the better black/white extreme until it passes."""
    extreme, best = best_extreme(grounds)
    if min_contrast(base, grounds) >= target:
        return base
    if best <= target:
        return extreme
    lo, hi = 0.0, 1.0
    for _ in range(28):
        mid = (lo + hi) / 2.0
        if min_contrast(mix(base, extreme, mid), grounds) >= target:
            hi = mid
        else:
            lo = mid
    return mix(base, extreme, hi)


def target_fill_luminance(bg_lum, fg_dark, threshold, desired_ratio, lo=0.02, hi=0.78):
    """Pick an element-fill luminance that stands out from bg without hurting text."""
    candidates = []
    for direction, target in (
        (1, desired_ratio * (bg_lum + 0.05) - 0.05),
        (-1, (bg_lum + 0.05) / desired_ratio - 0.05),
    ):
        lum = max(lo, min(hi, target))
        if fg_dark:
            fg_contrast = (lum + 0.05) / 0.05
        else:
            fg_contrast = 1.05 / (lum + 0.05)
        separation = (max(lum, bg_lum) + 0.05) / (min(lum, bg_lum) + 0.05)
        if fg_contrast + 1e-9 >= threshold:
            candidates.append((separation, direction, lum))
    if candidates:
        candidates.sort(key=lambda item: (item[0], item[1]))
        return candidates[-1][2]
    # No visible fill can satisfy the text target: stay on the readable side.
    return lo if not fg_dark else hi


def fill_color(base, bg_lum, fg_dark, threshold, desired_ratio):
    lum = target_fill_luminance(bg_lum, fg_dark, threshold, desired_ratio)
    return with_luminance(base, lum)


def hover_fill(accent, fg_dark, threshold):
    """Make hover visibly different from accent while improving/keeping contrast."""
    if fg_dark:
        return mix(accent, WHITE, 0.18)
    lighter = mix(accent, WHITE, 0.16)
    if contrast_ratio(WHITE, lighter) + 1e-9 >= threshold:
        return lighter
    return mix(accent, BLACK, 0.15)


def scheme_colors(active, inactive, light, progress):
    """Build the dark or light palette with consistent contrast and surface steps.

    Surfaces are tinted with the active colour and placed at fixed relative
    luminance targets so elevation steps stay visible and text/links/borders
    keep strong contrast against every surface.  ``progress`` (0..1) gently
    deepens the dark scheme or brightens the light scheme across the opaque
    lightness slider; the two branches meet at the midpoint without ever
    passing through low-contrast mid-grey surfaces.
    """
    p = max(0.0, min(1.0, float(progress)))
    if not light:
        tone = mix(DARK_BASE, active, 0.55)
        bg = with_luminance(tone, 0.016 + 0.0025 * p)
        surface = with_luminance(tone, 0.033 + 0.0035 * p)
        control_bg = with_luminance(tone, 0.0425 + 0.0045 * p)
        raised = with_luminance(tone, 0.053 + 0.004 * p)
        border = with_luminance(mix(DARK_BASE, active, 0.85), 0.160 + 0.04 * p)
        accent_tone = mix(active, DARK_BASE, 0.15)
        accent = with_luminance(accent_tone, 0.060 + 0.006 * p)
        accent_hover = with_luminance(mix(accent_tone, WHITE, 0.15), 0.075 + 0.008 * p)
        selection_bg = with_luminance(accent_tone, 0.050 + 0.006 * p)
        selection_fg = pick_foreground(
            DARK_SELECTION_FG, LIGHT_SELECTION_FG, [selection_bg, accent]
        )
        standard = [bg, surface, raised, control_bg]
        accents = [accent, selection_bg]
        grounds = standard + accents
        text = ensure_contrast(mix(FRONT, active, 0.05), standard, 10.0 - 0.5 * p, True)
        text = ensure_contrast(text, accents, 8.5, True)
        text_dim = ensure_contrast(mix(DIM, active, 0.12), grounds, 4.8, True)
        link = ensure_contrast(mix(active, WHITE, 0.60), grounds, 5.0, True)
        link_hover = ensure_contrast(mix(active, WHITE, 0.80), grounds, 6.0, True)
        link_visited = ensure_contrast(
            mix(mix(active, WHITE, 0.55), (196, 170, 232), 0.40), grounds, 5.0, True
        )
    else:
        tone = mix(WHITE, active, 0.40)
        bg = with_luminance(tone, 0.48 + 0.04 * p)
        control_bg = with_luminance(tone, 0.546 + 0.045 * p)
        surface = with_luminance(tone, 0.62 + 0.05 * p)
        raised = with_luminance(tone, 0.79 + 0.07 * p)
        border = with_luminance(mix(WHITE, active, 0.55), 0.24 - 0.05 * p)
        accent_tone = mix(WHITE, active, 0.65)
        accent = with_luminance(accent_tone, 0.50 + 0.05 * p)
        accent_hover = with_luminance(mix(accent_tone, WHITE, 0.20), 0.54 + 0.05 * p)
        selection_bg = with_luminance(accent_tone, 0.48 + 0.04 * p)
        selection_fg = pick_foreground(
            DARK_SELECTION_FG, LIGHT_SELECTION_FG, [selection_bg, accent]
        )
        grounds = [bg, surface, raised, control_bg, accent, selection_bg]
        text = ensure_contrast(mix((24, 26, 30), active, 0.04), grounds, 10.0, False)
        text_dim = ensure_contrast(mix((72, 78, 88), active, 0.05), grounds, 4.8, False)
        link_tone = mix(active, BLACK, 0.25)
        link = ensure_contrast(link_tone, grounds, 5.0, False)
        link_hover = ensure_contrast(mix(link_tone, BLACK, 0.30), grounds, 6.0, False)
        link_visited = ensure_contrast(
            mix(link_tone, (126, 80, 150), 0.45), grounds, 5.0, False
        )
    return {
        "accent": accent,
        "accentHover": accent_hover,
        "inactive": inactive,
        "bg": bg,
        "surface": surface,
        "raised": raised,
        "border": border,
        "text": text,
        "textDim": text_dim,
        "link": link,
        "linkHover": link_hover,
        "linkVisited": link_visited,
        "selectionBg": selection_bg,
        "selectionFg": selection_fg,
        "controlBg": control_bg,
    }


def link_target_contrast(best, kind):
    desired = {"link": 5.5, "hover": 6.5, "visited": 5.2}[kind]
    if best >= desired:
        return desired
    if kind == "link":
        if best >= 4.65:
            return max(4.55, best - 0.22)
        if best >= 4.5:
            return 4.5
        return max(0.0, best - 0.02)
    if kind == "hover":
        if best >= 4.8:
            return max(4.7, best - 0.05)
        if best >= 4.55:
            return 4.55
        return max(0.0, best - 0.01)
    # visited
    if best >= 4.7:
        return max(4.55, best - 0.18)
    if best >= 4.55:
        return 4.55
    return max(0.0, best - 0.03)


def link_color(kind, active, grounds, fg_layers):
    """Coloured, readable link tone: dark navy when text is dark, light tint when light."""
    extreme, best = best_extreme(grounds)
    if best < 4.5:
        # Mid-tone ceiling below 4.5: take the highest-contrast extreme; the
        # underline keeps links identifiable.
        return extreme
    target = link_target_contrast(best, kind)
    fg_dark = extreme == BLACK
    if fg_dark:
        if kind == "link":
            base = mix((0, 0, 110), active, 0.06)
        elif kind == "hover":
            base = mix((0, 24, 140), active, 0.08)
        else:
            base = mix((52, 0, 108), active, 0.05)
        lmin = min(relative_luminance(g) for g in grounds)
        lum = max(0.0004, (lmin + 0.05) / max(target, 0.001) - 0.05)
        lum = min(lum, 0.5)
    else:
        key = {"link": "link", "hover": "linkHover", "visited": "linkVisited"}[kind]
        base = fg_layers[key]
        lmax = max(relative_luminance(g) for g in grounds)
        lum = target * (lmax + 0.05) - 0.05
        lum = max(0.5, min(0.985, lum))
    return with_luminance(base, lum)


def palette_colors(active, inactive, level):
    amount = level / 100.0
    dark_layers, dark_fg = old_base_layers(active, inactive, False)
    light_layers, light_fg = old_base_layers(active, inactive, True)
    if level <= 0:
        layers = dark_layers
    elif level >= 100:
        layers = light_layers
    else:
        # Original linear blend of the old dark/light surfaces at level/100.
        layers = {
            key: mix(dark_layers[key], light_layers[key], amount)
            for key in dark_layers
        }

    # Use the earlier contrast-tuned colours only as tinted hue/saturation
    # carriers for buttons, selection and controls; their luminance is
    # steered below so text/links stay readable on every ground.
    dark_fills = scheme_colors(active, inactive, False, 0.0)
    light_fills = scheme_colors(active, inactive, True, 1.0)
    if level <= 0:
        base_accent = dark_fills["accent"]
        base_selection = dark_fills["selectionBg"]
        base_control = dark_fills["controlBg"]
    elif level >= 100:
        base_accent = light_fills["accent"]
        base_selection = light_fills["selectionBg"]
        base_control = light_fills["controlBg"]
    else:
        base_accent = mix(dark_fills["accent"], light_fills["accent"], amount)
        base_selection = mix(dark_fills["selectionBg"], light_fills["selectionBg"], amount)
        base_control = mix(dark_fills["controlBg"], light_fills["controlBg"], amount)

    bg, surface, raised = layers["bg"], layers["surface"], layers["raised"]
    surfaces = [bg, surface, raised]
    fg_extreme, best_surface = best_extreme(surfaces)
    fg_dark = fg_extreme == BLACK
    threshold = min(10.0, best_surface)
    bg_lum = relative_luminance(bg)

    control_bg = fill_color(base_control, bg_lum, fg_dark, threshold, 1.15)
    selection_bg = fill_color(base_selection, bg_lum, fg_dark, threshold, 1.30)
    accent = fill_color(base_accent, bg_lum, fg_dark, threshold, 1.45)
    accent_hover = hover_fill(accent, fg_dark, threshold)
    grounds = [bg, surface, raised, control_bg, accent, selection_bg, accent_hover]

    if level <= 0:
        fg_layers = dark_fg
    elif level >= 100:
        fg_layers = light_fg
    else:
        fg_layers = {
            key: mix(dark_fg[key], light_fg[key], amount)
            for key in dark_fg
        }
    text = ensure_best(fg_layers["text"], grounds, 10.0)
    text_dim = ensure_best(fg_layers["textDim"], grounds, 4.8)
    link = link_color("link", active, grounds, fg_layers)
    link_hover = link_color("hover", active, grounds, fg_layers)
    link_visited = link_color("visited", active, grounds, fg_layers)
    selection_fg = best_extreme(grounds)[0]
    return {
        "accent": accent,
        "accentHover": accent_hover,
        "inactive": inactive,
        "bg": bg,
        "surface": surface,
        "raised": raised,
        "border": layers["border"],
        "text": text,
        "textDim": text_dim,
        "link": link,
        "linkHover": link_hover,
        "linkVisited": link_visited,
        "selectionBg": selection_bg,
        "selectionFg": selection_fg,
        "controlBg": control_bg,
    }


def build_palette():
    active, inactive = read_theme_colors()
    level = read_lightness()
    colours = palette_colors(active, inactive, level)
    return {
        "mode": current_mode() or "klass",
        "light": relative_luminance(colours["bg"]) >= 0.18,
        "accent": rgb_hex(colours["accent"]),
        "accentHover": rgb_hex(colours["accentHover"]),
        "inactive": rgb_hex(colours["inactive"]),
        "bg": rgb_hex(colours["bg"]),
        "surface": rgb_hex(colours["surface"]),
        "raised": rgb_hex(colours["raised"]),
        "border": rgb_hex(colours["border"]),
        "text": rgb_hex(colours["text"]),
        "textDim": rgb_hex(colours["textDim"]),
        "link": rgb_hex(colours["link"]),
        "linkHover": rgb_hex(colours["linkHover"]),
        "linkVisited": rgb_hex(colours["linkVisited"]),
        "selectionBg": rgb_hex(colours["selectionBg"]),
        "selectionFg": rgb_hex(colours["selectionFg"]),
        "controlBg": rgb_hex(colours["controlBg"]),
    }


def script_candidates():
    candidates = []
    env_script = os.environ.get("KLASS_SCRIPT", "")
    if env_script:
        candidates.append(Path(env_script))
    home = Path.home()
    candidates.extend([
        home / ".local" / "bin" / "klass",
        home / ".local" / "share" / "klass" / "klass",
        Path("/usr/local/bin/klass"),
        Path("/usr/bin/klass"),
    ])
    return candidates


def _feed_fingerprint(parts, path):
    try:
        st = path.stat()
        parts.append((str(path), st.st_size, st.st_mtime_ns))
    except OSError:
        parts.append((str(path), None, None))


def palette_fingerprint():
    parts = []
    for path in (KWINRC, KLASS_SCHEDULE, LEGACY_KLASS_SCHEDULE, *script_candidates()):
        _feed_fingerprint(parts, path)
    return tuple(parts)


def state_fingerprint():
    parts = []
    _feed_fingerprint(parts, STATE_FILE)
    return tuple(parts)


def read_script_value(name):
    mode = current_mode()
    if not mode:
        return None
    env_script = os.environ.get("KLASS_SCRIPT", "")
    candidates = ([Path(env_script)] if env_script else []) + [
        Path.home() / ".local" / "bin" / "klass",
        Path.home() / ".local" / "share" / "klass" / "klass",
        Path("/usr/local/bin/klass"),
        Path("/usr/bin/klass"),
    ]
    script = next((path for path in candidates if path.is_file()), None)
    if script is None:
        return None
    prefix = mode.upper() + "_" + name + "="
    try:
        for raw in script.read_text(encoding="utf-8").splitlines():
            if raw.startswith(prefix):
                value = raw.split("=", 1)[1].strip().strip("\"'").lower()
                if value:
                    return value
    except OSError:
        pass
    return None


def read_lightness():
    """Read the Klass 0..100 opaque-theme lightness slider (legacy true/false too)."""
    value = read_script_value("LIGHT_THEME")
    if value is None:
        return 0
    if value in ("true", "yes", "on", "enabled"):
        return 100
    if value in ("false", "0", "off", "no", "disabled", ""):
        return 0
    try:
        return max(0, min(100, int(round(float(value)))))
    except (TypeError, ValueError):
        return 0


def read_glass_enabled():
    value = read_script_value("GLASS_ENABLED")
    if value is not None:
        return value not in ("false", "0", "off", "no", "disabled")
    raw = str(parse_kconfig(KWINRC).get("Plugins", {}).get("glassfixEnabled", "true")).strip().lower()
    return raw not in ("false", "0", "off", "no", "disabled")


def read_state_file():
    try:
        raw = STATE_FILE.read_text(encoding="utf-8").strip().lower()
    except OSError:
        return None
    if raw in ("on", "true", "1", "yes", "enabled"):
        return True
    if raw in ("off", "false", "0", "no", "disabled"):
        return False
    return None


def read_state():
    value = read_state_file()
    if value is not None:
        return value
    return read_glass_enabled()


def write_bool_file(path, enabled):
    try:
        path.parent.mkdir(parents=True, exist_ok=True)
        text = "on\n" if enabled else "off\n"
        try:
            if path.read_text(encoding="utf-8") == text:
                return
        except OSError:
            pass
        tmp = path.with_suffix(".tmp")
        tmp.write_text(text, encoding="utf-8")
        os.replace(tmp, path)
    except OSError:
        pass


def write_state(enabled):
    write_bool_file(STATE_FILE, enabled)


def send_message(message):
    data = json.dumps(message, separators=(",", ":")).encode("utf-8")
    sys.stdout.buffer.write(struct.pack("=I", len(data)))
    sys.stdout.buffer.write(data)
    sys.stdout.buffer.flush()


def read_message(stream):
    header = stream.read(4)
    if not header:
        return None
    while len(header) < 4:
        chunk = stream.read(4 - len(header))
        if not chunk:
            return None
        header += chunk
    (length,) = struct.unpack("=I", header)
    if length > 64 * 1024 * 1024:
        return None
    body = stream.read(length)
    while len(body) < length:
        chunk = stream.read(length - len(body))
        if not chunk:
            return None
        body += chunk
    return json.loads(body.decode("utf-8"))


def reader_thread(inbox):
    stream = sys.stdin.buffer
    while True:
        try:
            message = read_message(stream)
        except Exception:
            continue
        if message is None:
            inbox.put(None)
            return
        inbox.put(message)


def theme_message():
    palette = build_palette()
    return {"type": "theme", "palette": palette, "mode": palette.get("mode", "")}


def state_message(enabled=None, glass=None):
    if enabled is None:
        enabled = read_state()
    if glass is None:
        glass = read_glass_enabled()
    return {"type": "state", "enabled": bool(enabled), "glassEnabled": bool(glass)}


def theme_signature(palette):
    return tuple(sorted(palette.items()))


def main():
    inbox = queue.Queue()
    threading.Thread(target=reader_thread, args=(inbox,), daemon=True).start()

    last_theme_sig = None
    last_glass = read_glass_enabled()
    last_state = read_state()
    last_palette_fp = palette_fingerprint()
    last_state_fp = state_fingerprint()

    palette = build_palette()
    send_message(theme_message())
    last_theme_sig = theme_signature(palette)
    send_message(state_message(last_state, last_glass))

    while True:
        try:
            message = inbox.get(timeout=0.15)
        except queue.Empty:
            message = "__tick__"

        if message is None:
            return 0
        if isinstance(message, dict):
            kind = message.get("type")
            if kind == "getTheme":
                msg = theme_message()
                send_message(msg)
                last_theme_sig = theme_signature(msg["palette"])
            elif kind == "getState":
                send_message(state_message(last_state, last_glass))
            elif kind == "setState":
                enabled = bool(message.get("enabled"))
                write_state(enabled)
                last_state = enabled
                last_state_fp = state_fingerprint()
                send_message({"type": "ack", "enabled": enabled})
            elif kind == "setEnabled":
                enabled = bool(message.get("enabled"))
                write_bool_file(ENABLED_FILE, enabled)
                send_message({"type": "ack", "kind": "setEnabled", "enabled": enabled})
            elif kind == "ping":
                send_message({"type": "pong"})

        # Only rebuild the palette/glass state when a source file changes.
        palette_fp = palette_fingerprint()
        if palette_fp != last_palette_fp:
            last_palette_fp = palette_fp
            glass = read_glass_enabled()
            if glass != last_glass:
                last_glass = glass
                # The active Klass theme's Glass switch changed: follow it.
                write_state(glass)
                last_state_fp = state_fingerprint()
            palette = build_palette()
            signature = theme_signature(palette)
            if signature != last_theme_sig:
                last_theme_sig = signature
                send_message({"type": "theme", "palette": palette, "mode": palette.get("mode", "")})

        state_fp = state_fingerprint()
        if state_fp != last_state_fp:
            last_state_fp = state_fp
            state = read_state()
            if state != last_state:
                last_state = state
                send_message(state_message(last_state, last_glass))


if __name__ == "__main__":
    try:
        code = main()
    except (BrokenPipeError, KeyboardInterrupt):
        code = 0
    os._exit(code)
