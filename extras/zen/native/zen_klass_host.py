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
KLASS_SCHEDULE = Path.home() / ".klass-schedule"
STATE_FILE = STATE_HOME / "klass" / "zen-transparency"

BASE_SURFACE = (35, 35, 35)
LIGHT_BASE_SURFACE = (242, 242, 242)
FRONT = (242, 242, 238)
DIM = (170, 178, 188)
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
    try:
        for line in KLASS_SCHEDULE.read_text(encoding="utf-8").splitlines():
            if line.startswith("_MODE="):
                return line.split("=", 1)[1].strip().strip('"').strip("'").lower()
    except OSError:
        pass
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


def readable_on_light(c, target_luminance=0.36):
    """Scale a colour down until it is readable on a light surface."""
    current = luminance(c)
    if current <= target_luminance or current <= 0.0:
        return clamp_rgb(c)
    factor = target_luminance / current
    return clamp_rgb(x * factor for x in c)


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


def base_palette_colors(active, inactive, light):
    if light:
        bg = mix((255, 255, 255), active, 0.47)
        surface = mix((255, 255, 255), active, 0.42)
        raised = mix((255, 255, 255), active, 0.31)
        border = mix((255, 255, 255), active, 0.70)
        text = mix((24, 26, 30), active, 0.04)
        text_dim = mix((72, 78, 88), active, 0.05)
        accent = mix(active, (16, 18, 22), 0.18)
        accent_hover = mix(accent, (255, 255, 255), 0.10)
        link = readable_on_light(mix(active, (0, 0, 0), 0.30), 0.30)
        link_hover = readable_on_light(mix(link, (0, 0, 0), 0.15), 0.26)
        link_visited = mix(link, (126, 90, 180), 0.30)
        selection_bg = active
        selection_fg = (20, 22, 24) if luminance(selection_bg) > 0.55 else (245, 245, 245)
        control_bg = mix((255, 255, 255), active, 0.55)
    else:
        bg = mix(BASE_SURFACE, active, 0.18)
        surface = mix(BASE_SURFACE, active, 0.26)
        raised = mix(BASE_SURFACE, active, 0.34)
        border = mix(BASE_SURFACE, active, 0.46)
        text = mix(FRONT, active, 0.05)
        text_dim = mix(DIM, active, 0.16)
        accent = active
        accent_hover = mix(active, (255, 255, 255), 0.25)
        link = mix(active, (255, 255, 255), 0.48)
        link_hover = mix(active, (255, 255, 255), 0.72)
        link_visited = mix(link, (196, 170, 232), 0.35)
        selection_bg = mix(BASE_SURFACE, active, 0.68)
        selection_fg = (20, 22, 24) if luminance(selection_bg) > 0.55 else (245, 245, 245)
        control_bg = mix(BASE_SURFACE, active, 0.30)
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


def pick_foreground(dark_value, light_value, grounds):
    def worst(value):
        return min(contrast_ratio(value, ground) for ground in grounds)
    return dark_value if worst(dark_value) >= worst(light_value) else light_value


def blend_palette(dark, light, amount):
    blur_surfaces = ("bg", "surface", "raised", "border", "accent", "accentHover", "selectionBg", "controlBg")
    out = {key: mix(dark[key], light[key], amount) for key in blur_surfaces}
    grounds = [out[key] for key in ("bg", "surface", "raised", "controlBg")]
    for key in ("text", "textDim", "link", "linkHover", "linkVisited"):
        out[key] = pick_foreground(dark[key], light[key], grounds)
    out["selectionFg"] = pick_foreground(dark["selectionFg"], light["selectionFg"], [out["selectionBg"]])
    out["inactive"] = dark["inactive"]
    return out


def build_palette():
    active, inactive = read_theme_colors()
    level = read_lightness()
    dark = base_palette_colors(active, inactive, False)
    light = base_palette_colors(active, inactive, True)
    if level <= 0:
        colours = dark
    elif level >= 100:
        colours = light
    else:
        colours = blend_palette(dark, light, level / 100.0)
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


def write_state(enabled):
    try:
        STATE_FILE.parent.mkdir(parents=True, exist_ok=True)
        text = "on\n" if enabled else "off\n"
        try:
            if STATE_FILE.read_text(encoding="utf-8") == text:
                return
        except OSError:
            pass
        tmp = STATE_FILE.with_suffix(".tmp")
        tmp.write_text(text, encoding="utf-8")
        os.replace(tmp, STATE_FILE)
    except OSError:
        pass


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

    send_message(theme_message())
    last_theme_sig = theme_signature(build_palette())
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
                send_message({"type": "ack", "enabled": enabled})
            elif kind == "ping":
                send_message({"type": "pong"})

        glass = read_glass_enabled()
        if glass != last_glass:
            last_glass = glass
            # The active Klass theme's Glass switch changed: follow it.
            write_state(glass)

        state = read_state()
        if state != last_state:
            last_state = state
            send_message(state_message(last_state, last_glass))

        palette = build_palette()
        signature = theme_signature(palette)
        if signature != last_theme_sig:
            last_theme_sig = signature
            send_message({"type": "theme", "palette": palette, "mode": palette.get("mode", "")})


if __name__ == "__main__":
    try:
        code = main()
    except (BrokenPipeError, KeyboardInterrupt):
        code = 0
    os._exit(code)
