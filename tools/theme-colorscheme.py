#!/usr/bin/env python3
"""Build Klass's opaque colour scheme from the active theme colours.

Usage: theme-colorscheme.py opaque --base klass.colors --output klass-opaque.colors
                                   [--active r,g,b or #AARRGGBB] [--inactive r,g,b]
                                   [--lightness 0..100] [--mode dark|light]

Klass uses translucent window colours so the Glass effect can blur behind them. When Glass
is disabled those surfaces must be opaque, but they should still follow the active Klass
theme's colour. This takes the Klass palette, composites its translucent backgrounds onto
an opaque base, tints them with the active/inactive theme colours, and writes a new KDE
colour scheme (klass-opaque.colors). --lightness runs from 0 (the dark base) to 100 (a
light base with dark foregrounds); values between blend the surface palette continuously.
--mode dark|light is still accepted for older callers.
"""
import argparse
import configparser
import importlib.util
import math
import os
import stat
import sys
import tempfile
from pathlib import Path

BASE_SURFACE = (35, 35, 35)
LIGHT_BASE_SURFACE = (242, 242, 242)

# Light variants keep the same hierarchy as the dark Klass scheme, but tint their
# surfaces from white towards the mode colour so the result is a coloured pastel rather
# than a neutral white/grey theme. The values are the fraction of the mode colour in
# white: Window is the main tinted ground, View/raised areas are lighter, and buttons,
# headers and complementary surfaces carry a little more colour.
LIGHT_BACKGROUND_TINTS = {
    "Colors:Window": 0.47,
    "Colors:View": 0.37,
    "Colors:Button": 0.49,
    "Colors:Header": 0.51,
    "Colors:Header][Inactive": 0.45,
    "Colors:Tooltip": 0.29,
    "Colors:Complementary": 0.55,
}


def tint_light(theme_colour, amount):
    """Mix a mode colour into white for a light, coloured surface."""
    return mix((255, 255, 255), theme_colour, amount)


def parse_color(text):
    """Parse 'r,g,b[,a]', '#AARRGGBB' or '#RRGGBB' into (r, g, b, a)."""
    text = str(text or "").strip()
    if not text:
        return None
    parts = [p.strip() for p in text.split(",")]
    if len(parts) >= 3:
        try:
            vals = [float(x) for x in parts[:4 if len(parts) >= 4 else 3]]
            if not all(math.isfinite(x) for x in vals):
                return None
            r, g, b = [int(round(x)) for x in vals[:3]]
            a = int(round(vals[3])) if len(vals) >= 4 else 255
        except (TypeError, ValueError, OverflowError):
            return None
        return (max(0, min(255, r)), max(0, min(255, g)), max(0, min(255, b)), max(0, min(255, a)))
    h = text.lstrip("#")
    if len(h) == 8:
        try:
            # Theme tint values in klass are #AARRGGBB (alpha first).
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


def clamp_rgb(v):
    v = list(v)
    return tuple(max(0, min(255, int(round(x)))) for x in v[:3])


def mix(a, b, amount):
    amount = max(0.0, min(1.0, amount))
    return clamp_rgb((a[i] * (1.0 - amount) + b[i] * amount) for i in range(3))


def lighten(c, amount):
    return mix(c, (255, 255, 255), amount)


def composite(c, base=BASE_SURFACE):
    """Composite an RGBA colour over the base surface and make it opaque."""
    r, g, b, a = c
    f = a / 255.0
    return clamp_rgb((r * f + base[i] * (1.0 - f) for i, r in enumerate((r, g, b))))


def luminance(c):
    return (0.2126 * c[0] + 0.7152 * c[1] + 0.0722 * c[2]) / 255.0


def fmt(c):
    r, g, b = clamp_rgb(c)
    return "%d,%d,%d" % (r, g, b)


def opaque(parsed, base=BASE_SURFACE):
    if parsed[3] >= 255:
        return clamp_rgb(parsed)
    return composite(parsed, base)


def darken(c, amount):
    return mix(c, (0, 0, 0), amount)


def readable_on_light(c, target_luminance=0.36):
    """Scale a foreground colour down until it is readable on a light surface."""
    current = luminance(c)
    if current <= target_luminance or current <= 0.0:
        return clamp_rgb(c)
    factor = target_luminance / current
    return clamp_rgb(x * factor for x in c)


def blend_theme(base, theme, amount):
    return mix(base, theme, amount)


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


def pick_foreground(dark_value, light_value, background):
    """Use the dark/light variant's foreground that has more contrast on this surface."""
    if dark_value is None:
        return light_value
    if light_value is None:
        return dark_value
    if contrast_ratio(dark_value, background) >= contrast_ratio(light_value, background):
        return dark_value
    return light_value


def blend_variants(dark, light, amount):
    """Blend the dark and light opaque schemes, choosing readable foregrounds."""
    amount = max(0.0, min(1.0, amount))
    out = configparser.ConfigParser(interpolation=None)
    out.optionxform = str
    for section in dark.sections():
        out.add_section(section)
        section_background = None
        if section.startswith("Colors:"):
            dark_bg = parse_color(dark.get(section, "BackgroundNormal", fallback=""))
            light_bg = parse_color(light.get(section, "BackgroundNormal", fallback=""))
            if dark_bg and light_bg:
                section_background = mix(dark_bg[:3], light_bg[:3], amount)
        wm_backgrounds = {}
        if section == "WM":
            for key in ("activeBackground", "inactiveBackground"):
                dark_bg = parse_color(dark.get(section, key, fallback=""))
                light_bg = parse_color(light.get(section, key, fallback=""))
                if dark_bg and light_bg:
                    wm_backgrounds[key] = mix(dark_bg[:3], light_bg[:3], amount)
        for key, dark_text in dark.items(section):
            dark_color = parse_color(dark_text)
            light_text = light.get(section, key, fallback=None)
            light_color = parse_color(light_text) if light_text is not None else None
            if dark_color is None or light_color is None:
                if dark_color is not None and light_color is None:
                    out.set(section, key, fmt(dark_color))
                elif light_color is not None and dark_color is None:
                    out.set(section, key, fmt(light_color))
                else:
                    out.set(section, key, light_text if (light_text is not None and amount >= 0.5) else dark_text)
                continue
            if section.startswith("Colors:"):
                if key.startswith("Foreground"):
                    if section_background is None:
                        section_background = (35, 35, 35)
                    out.set(section, key, fmt(pick_foreground(dark_color, light_color, section_background)))
                else:
                    out.set(section, key, fmt(mix(dark_color[:3], light_color[:3], amount)))
            elif section == "WM":
                if key in ("activeBackground", "inactiveBackground"):
                    out.set(section, key, fmt(mix(dark_color[:3], light_color[:3], amount)))
                elif key == "activeForeground" and "activeBackground" in wm_backgrounds:
                    out.set(section, key, fmt(pick_foreground(dark_color, light_color, wm_backgrounds["activeBackground"])))
                elif key == "inactiveForeground" and "inactiveBackground" in wm_backgrounds:
                    out.set(section, key, fmt(pick_foreground(dark_color, light_color, wm_backgrounds["inactiveBackground"])))
                else:
                    out.set(section, key, fmt(mix(dark_color[:3], light_color[:3], amount)))
            else:
                out.set(section, key, fmt(mix(dark_color[:3], light_color[:3], amount)))
    return out


def selection_ink(background):
    """Pick the dark or light selection ink with the higher contrast."""
    dark = (20, 22, 24)
    light = (245, 245, 245)
    return dark if contrast_ratio(dark, background) >= contrast_ratio(light, background) else light


def generate_light(parser, out, active, inactive):
    for section in parser.sections():
        if not section.startswith("Colors:"):
            continue
        is_selection = section == "Colors:Selection"
        is_inactive = "Inactive" in section
        theme_colour = inactive if is_inactive else active
        selection_text = selection_ink(theme_colour)
        # Keep Klass's saturated active-colour backgrounds in both styles:
        # neutral white/grey Pastel surfaces washed the app windows out.
        tint_amount = LIGHT_BACKGROUND_TINTS.get(section, 0.26)
        alternate_delta = 0.07
        for key, value in parser.items(section):
            parsed = parse_color(value)
            if parsed is None:
                continue
            if key == "BackgroundNormal":
                if is_selection:
                    colour = theme_colour
                else:
                    colour = tint_light(theme_colour, tint_amount)
            elif key == "BackgroundAlternate":
                if is_selection:
                    colour = darken(theme_colour, 0.12)
                else:
                    colour = tint_light(theme_colour, min(1.0, tint_amount + alternate_delta))
            elif key == "DecorationFocus":
                colour = theme_colour
            elif key == "DecorationHover":
                colour = darken(theme_colour, 0.14)
            elif key.startswith("Foreground"):
                if is_selection:
                    if key in ("ForegroundNormal", "ForegroundActive", "ForegroundInactive"):
                        colour = selection_text
                    else:
                        colour = readable_on_light(mix(parsed, theme_colour, 0.15), 0.30)
                elif key == "ForegroundNormal":
                    colour = mix((24, 26, 30), theme_colour, 0.05)
                elif key == "ForegroundActive":
                    colour = mix(theme_colour, (18, 20, 24), 0.35)
                elif key == "ForegroundInactive":
                    colour = mix((96, 101, 108), theme_colour, 0.08)
                elif key == "ForegroundLink":
                    colour = readable_on_light(mix(parsed, theme_colour, 0.15), 0.34)
                else:
                    colour = readable_on_light(parsed, 0.36)
            else:
                colour = opaque(parsed, LIGHT_BASE_SURFACE)
            out.set(section, key, fmt(colour))

    if parser.has_section("WM"):
        for key, value in parser.items("WM"):
            parsed = parse_color(value)
            if parsed is None:
                continue
            if key == "activeBackground":
                out.set("WM", key, fmt(tint_light(active, 0.53)))
            elif key == "inactiveBackground":
                out.set("WM", key, fmt(tint_light(inactive, 0.43)))
            elif key == "activeForeground":
                out.set("WM", key, fmt(mix((24, 26, 30), active, 0.05)))
            elif key == "inactiveForeground":
                out.set("WM", key, fmt(mix((102, 107, 114), inactive, 0.06)))
            else:
                out.set("WM", key, fmt(opaque(parsed, LIGHT_BASE_SURFACE)))

    if out.has_section("ColorEffects:Disabled"):
        out.set("ColorEffects:Disabled", "Color", fmt(tint_light(active, 0.55)))
    if out.has_section("ColorEffects:Inactive"):
        out.set("ColorEffects:Inactive", "Color", fmt(mix(tint_light(active, 0.70), (90, 94, 100), 0.25)))


def generate(base_path, output_path, active, inactive, light=False, lightness=None):
    parser = configparser.ConfigParser(interpolation=None)
    parser.optionxform = str
    with open(base_path, encoding="utf-8") as f:
        parser.read_file(f)

    level = resolve_lightness(light, lightness)

    def build(use_light):
        # Keep the source's case and order; headerless [ColorEffects:...] sections stay untouched.
        scheme = configparser.ConfigParser(interpolation=None)
        scheme.optionxform = str
        for section in parser.sections():
            scheme.add_section(section)
            for key, value in parser.items(section):
                scheme.set(section, key, value)
        if use_light:
            generate_light(parser, scheme, active, inactive)
        else:
            generate_dark(parser, scheme, active, inactive)
        return scheme

    if level <= 0:
        out = build(False)
    elif level >= 100:
        out = build(True)
    else:
        out = blend_variants(build(False), build(True), level / 100.0)

    if out.has_section("General"):
        out.set("General", "ColorScheme", "klass-opaque")
        out.set("General", "Name", "Klass Opaque")

    target = Path(output_path).resolve(strict=False)
    target.parent.mkdir(parents=True, exist_ok=True)
    try:
        old_stat = target.stat()
    except OSError:
        old_stat = None
    data_text = []
    import io
    buf = io.StringIO()
    out.write(buf, space_around_delimiters=False)
    data_text = buf.getvalue().encode("utf-8")
    fd, tmp_name = tempfile.mkstemp(prefix="." + target.name + ".", suffix=".tmp", dir=str(target.parent))
    tmp = Path(tmp_name)
    fd_owned = True
    try:
        os.fchmod(fd, stat.S_IMODE(old_stat.st_mode) if old_stat is not None else 0o644)
        if old_stat is not None:
            try:
                os.fchown(fd, old_stat.st_uid, old_stat.st_gid)
            except OSError:
                pass
        with os.fdopen(fd, "wb") as f:
            fd_owned = False
            f.write(data_text)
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

def generate_dark(parser, out, active, inactive):
    background_amounts = {
        "Colors:Window": (0.18, 0.24),
        "Colors:View": (0.14, 0.20),
        "Colors:Button": (0.20, 0.26),
        "Colors:Header": (0.22, 0.28),
        "Colors:Header][Inactive": (0.16, 0.22),
        "Colors:Tooltip": (0.22, 0.26),
        "Colors:Complementary": (0.28, 0.34),
    }

    for section in parser.sections():
        if not section.startswith("Colors:"):
            continue
        is_selection = section == "Colors:Selection"
        is_inactive = "Inactive" in section
        theme_colour = inactive if is_inactive else active
        # Keep Klass's saturated active-colour backgrounds (18% theme over the
        # opaque Klass base); the weak neutral Pastel base looked grey.
        amounts = background_amounts.get(section, (0.18, 0.24))
        text = None
        for key, value in parser.items(section):
            parsed = parse_color(value)
            if parsed is None:
                continue
            if key in ("BackgroundNormal", "BackgroundAlternate"):
                if is_selection:
                    base = theme_colour if key == "BackgroundNormal" else lighten(theme_colour, 0.14)
                    out.set(section, key, fmt(base))
                else:
                    # Composite translucent Klass surfaces onto the dark base, then let the theme tint them.
                    base = opaque(parsed)
                    amount = amounts[0] if key == "BackgroundNormal" else amounts[1]
                    out.set(section, key, fmt(blend_theme(base, theme_colour, amount)))
            elif key == "DecorationFocus":
                out.set(section, key, fmt(theme_colour))
            elif key == "DecorationHover":
                out.set(section, key, fmt(lighten(theme_colour, 0.25)))
            elif key == "ForegroundActive":
                out.set(section, key, fmt(mix(theme_colour, (245, 245, 245), 0.45)))
            else:
                if is_selection and key in ("ForegroundNormal", "ForegroundInactive"):
                    if text is None:
                        text = selection_ink(theme_colour)
                    out.set(section, key, fmt(text))
                else:
                    out.set(section, key, fmt(opaque(parsed)))

        if is_selection:
            if text is None:
                text = selection_ink(theme_colour)
            out.set(section, "ForegroundNormal", fmt(text))
            out.set(section, "ForegroundActive", fmt(text))
            out.set(section, "ForegroundInactive", fmt(text))

    if parser.has_section("WM"):
        for key, value in parser.items("WM"):
            parsed = parse_color(value)
            if parsed is None:
                continue
            if key == "activeBackground":
                out.set("WM", key, fmt(blend_theme(composite(parsed), active, 0.30)))
            elif key == "inactiveBackground":
                out.set("WM", key, fmt(blend_theme(composite(parsed), inactive, 0.26)))
            else:
                out.set("WM", key, fmt(opaque(parsed)))



def main():
    parser = argparse.ArgumentParser(add_help=True)
    sub = parser.add_subparsers(dest="command", required=True)
    opaque_parser = sub.add_parser("opaque")
    opaque_parser.add_argument("--base", required=True)
    opaque_parser.add_argument("--output", required=True)
    opaque_parser.add_argument("--active", default="")
    opaque_parser.add_argument("--inactive", default="")
    opaque_parser.add_argument("--lightness", type=float, default=None)
    opaque_parser.add_argument("--mode", choices=("dark", "light"), default="dark")
    args = parser.parse_args()

    if args.command != "opaque":
        return 2
    if args.lightness is not None and not math.isfinite(args.lightness):
        parser.error("--lightness must be a finite number")
    active = parse_color(args.active)
    inactive = parse_color(args.inactive)
    if active is None or inactive is None:
        # A neutral fallback based on Klass's own window accent.
        active = active or (76, 91, 91, 255)
        inactive = inactive or (67, 74, 74, 255)
    generate(args.base, args.output, clamp_rgb(active), clamp_rgb(inactive),
             light=(args.mode == "light"), lightness=args.lightness)
    return 0


if __name__ == "__main__":
    sys.exit(main())
