#!/usr/bin/env python3
"""Extract sttm's accent colour from a wallpaper.

sttm used PIL's quantize(colors=5) and picked the most common bucket that was neither near
black nor near white. Reimplementing that with QImage would give a different palette, so the
settings page keeps this small helper as the colour source. Prints one #RRGGBB colour.
"""
import sys

from PIL import Image

if len(sys.argv) != 2:
    print("usage: theme-palette.py <image>", file=sys.stderr)
    sys.exit(2)

path = sys.argv[1]
try:
    img = Image.open(path).convert("RGB")
except Exception as e:  # unreadable file: let the caller keep its current colour
    print(str(e), file=sys.stderr)
    sys.exit(1)

img = img.resize((100, 100))
palette = img.quantize(colors=5)
colors = sorted(palette.getcolors(), key=lambda item: item[0], reverse=True)

choice = None
for _count, idx in colors:
    r, g, b = palette.getpalette()[idx * 3:idx * 3 + 3]
    if all(v < 40 for v in (r, g, b)) or all(v > 220 for v in (r, g, b)):
        continue
    choice = (r, g, b)
    break
if choice is None and colors:
    idx = colors[0][1]
    choice = tuple(palette.getpalette()[idx * 3:idx * 3 + 3])

if choice is None:
    print("no colours in image", file=sys.stderr)
    sys.exit(1)

print("#%02X%02X%02X" % choice)
