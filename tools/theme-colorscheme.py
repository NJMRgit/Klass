#!/usr/bin/env python3
"""Build Klass's opaque colour scheme from the active theme colours.

Usage: theme-colorscheme.py opaque --base glassd.colors --output glassd-opaque.colors
                                   [--active r,g,b or #AARRGGBB] [--inactive r,g,b]

Glass'd uses translucent window colours so the Glass effect can blur behind them. When Glass
is disabled those surfaces must be opaque, but they should still follow the active Klass
theme's colour. This takes the Glass'd palette, composites its translucent backgrounds onto
an opaque dark base, tints them with the active/inactive theme colours, and writes a new
KDE colour scheme (glassd-opaque.colors).
"""
import argparse
import configparser
import os
import sys

BASE_SURFACE = (35, 35, 35)


def parse_color(text):
    """Parse 'r,g,b[,a]', '#AARRGGBB' or '#RRGGBB' into (r, g, b, a)."""
    text = str(text or "").strip()
    if not text:
        return None
    parts = [p.strip() for p in text.split(",")]
    if len(parts) >= 3:
        try:
            r, g, b = [int(round(float(x))) for x in parts[:3]]
            a = int(round(float(parts[3]))) if len(parts) >= 4 else 255
        except Exception:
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


def composite(c):
    """Composite an RGBA colour over the dark base surface and make it opaque."""
    r, g, b, a = c
    f = a / 255.0
    return clamp_rgb((r * f + BASE_SURFACE[i] * (1.0 - f) for i, r in enumerate((r, g, b))))


def luminance(c):
    return (0.2126 * c[0] + 0.7152 * c[1] + 0.0722 * c[2]) / 255.0


def fmt(c):
    r, g, b = clamp_rgb(c)
    return "%d,%d,%d" % (r, g, b)


def opaque(parsed):
    if parsed[3] >= 255:
        return clamp_rgb(parsed)
    return composite(parsed)


def blend_theme(base, theme, amount):
    return mix(base, theme, amount)


def generate(base_path, output_path, active, inactive):
    parser = configparser.ConfigParser(interpolation=None)
    parser.optionxform = str
    with open(base_path, encoding="utf-8") as f:
        parser.read_file(f)

    # Keep the source's case and order; headerless [ColorEffects:...] sections stay untouched.
    out = configparser.ConfigParser(interpolation=None)
    out.optionxform = str
    for section in parser.sections():
        out.add_section(section)
        for key, value in parser.items(section):
            out.set(section, key, value)

    background_amounts = {
        "Colors:Window": (0.18, 0.24),
        "Colors:View": (0.14, 0.20),
        "Colors:Button": (0.20, 0.26),
        "Colors:Header": (0.22, 0.28),
        "Colors:Header][Inactive": (0.16, 0.22),
        "Colors:Tooltip": (0.22, 0.26),
        "Colors:Complementary": (0.28, 0.34),
    }

    selection_colours = {}
    for section in parser.sections():
        if not section.startswith("Colors:"):
            continue
        is_selection = section == "Colors:Selection"
        is_inactive = "Inactive" in section
        theme_colour = inactive if is_inactive else active
        if is_selection:
            selection_colours[section] = theme_colour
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
                    # Composite translucent Glass'd surfaces onto the dark base, then let the theme tint them.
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
                        text = (20, 22, 24) if luminance(theme_colour) > 0.55 else (235, 235, 235)
                    out.set(section, key, fmt(text))
                else:
                    out.set(section, key, fmt(opaque(parsed)))

        if is_selection:
            if text is None:
                text = (20, 22, 24) if luminance(theme_colour) > 0.55 else (235, 235, 235)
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

    if out.has_section("General"):
        out.set("General", "ColorScheme", "glassd-opaque")
        out.set("General", "Name", "Glass'd Opaque")

    os.makedirs(os.path.dirname(os.path.abspath(output_path)), exist_ok=True)
    tmp = output_path + ".tmp"
    with open(tmp, "w", encoding="utf-8") as f:
        out.write(f, space_around_delimiters=False)
    os.replace(tmp, output_path)


def main():
    parser = argparse.ArgumentParser(add_help=True)
    sub = parser.add_subparsers(dest="command", required=True)
    opaque_parser = sub.add_parser("opaque")
    opaque_parser.add_argument("--base", required=True)
    opaque_parser.add_argument("--output", required=True)
    opaque_parser.add_argument("--active", default="")
    opaque_parser.add_argument("--inactive", default="")
    args = parser.parse_args()

    if args.command != "opaque":
        return 2
    active = parse_color(args.active)
    inactive = parse_color(args.inactive)
    if active is None or inactive is None:
        # A neutral fallback based on Glass'd's own window accent.
        active = active or (76, 91, 91, 255)
        inactive = inactive or (67, 74, 74, 255)
    generate(args.base, args.output, clamp_rgb(active), clamp_rgb(inactive))
    return 0


if __name__ == "__main__":
    sys.exit(main())
