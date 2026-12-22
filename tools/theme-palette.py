#!/usr/bin/env python3
"""Extract an accent colour from a wallpaper.

Usage: theme-palette.py <image> [dominant|average|vibrant|muted]
Prints one #RRGGBB colour.
"""
import colorsys
import sys
from PIL import Image

if len(sys.argv) not in (2, 3):
    print("usage: theme-palette.py <image> [dominant|average|vibrant|muted]", file=sys.stderr)
    sys.exit(2)

path = sys.argv[1]
method = (sys.argv[2] if len(sys.argv) == 3 else "dominant").lower()
try:
    img = Image.open(path).convert("RGB")
except Exception as e:  # unreadable file: let the caller keep its current colour
    print(str(e), file=sys.stderr)
    sys.exit(1)

img = img.resize((100, 100))

def usable(rgb):
    return not (all(v < 40 for v in rgb) or all(v > 220 for v in rgb))

def from_palette(palette, choose):
    colors = sorted(palette.getcolors(), key=lambda item: item[0], reverse=True)
    candidates = []
    for _count, idx in colors:
        r, g, b = palette.getpalette()[idx * 3:idx * 3 + 3]
        if usable((r, g, b)):
            candidates.append((r, g, b))
    if candidates:
        return choose(candidates)
    if colors:
        idx = colors[0][1]
        return tuple(palette.getpalette()[idx * 3:idx * 3 + 3])
    return None

def score_vibrant(rgb):
    h, s, v = colorsys.rgb_to_hsv(*(c / 255.0 for c in rgb))
    return s * 0.75 + v * 0.25

def score_muted(rgb):
    h, s, v = colorsys.rgb_to_hsv(*(c / 255.0 for c in rgb))
    return (1.0 - s) * 0.65 + (1.0 - abs(v - 0.5) * 2.0) * 0.35

if method == "average":
    pixels = list(img.get_flattened_data()) if hasattr(img, "get_flattened_data") else list(img.getdata())
    count = max(len(pixels), 1)
    choice = (
        round(sum(p[0] for p in pixels) / count),
        round(sum(p[1] for p in pixels) / count),
        round(sum(p[2] for p in pixels) / count),
    )
elif method == "vibrant":
    palette = img.quantize(colors=8)
    choice = from_palette(palette, lambda cs: max(cs, key=score_vibrant))
elif method == "muted":
    palette = img.quantize(colors=8)
    choice = from_palette(palette, lambda cs: max(cs, key=score_muted))
else:
    palette = img.quantize(colors=5)
    choice = from_palette(palette, lambda cs: cs[0])

if choice is None:
    print("no colours in image", file=sys.stderr)
    sys.exit(1)

print("#%02X%02X%02X" % choice)
