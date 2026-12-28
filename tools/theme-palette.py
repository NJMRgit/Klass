#!/usr/bin/env python3
"""Extract an accent colour from a wallpaper.

Usage: theme-palette.py <image> [dominant|average|vibrant|muted]
Prints one #RRGGBB colour.
"""
import json
import os
import sys

if len(sys.argv) not in (2, 3):
    print("usage: theme-palette.py <image> [dominant|average|vibrant|muted]", file=sys.stderr)
    sys.exit(2)

path = sys.argv[1]
method = (sys.argv[2] if len(sys.argv) == 3 else "dominant").lower()
METHODS = ("dominant", "average", "vibrant", "muted")
if method not in METHODS:
    print("usage: theme-palette.py <image> [dominant|average|vibrant|muted]", file=sys.stderr)
    sys.exit(2)

CACHE_LIMIT = 128


def cache_path():
    base = os.environ.get("XDG_CACHE_HOME") or os.path.join(os.path.expanduser("~"), ".cache")
    return os.path.join(base, "klass", "theme-palette-cache.txt")


def load_cache():
    entries = {}
    try:
        with open(cache_path(), "r", encoding="utf-8") as handle:
            raw = json.loads(handle.read())
        if not isinstance(raw, dict) or raw.get("version") != 2:
            return entries
        for item in raw.get("entries", []):
            if not isinstance(item, list) or len(item) != 2:
                continue
            key, value = item
            if (isinstance(key, list) and len(key) == 7
                    and all(isinstance(part, str) for part in key)
                    and isinstance(value, str) and len(value) == 7 and value.startswith("#")):
                entries[tuple(key)] = value
    except Exception:
        pass
    return entries


def save_cache(entries):
    try:
        target = cache_path()
        directory = os.path.dirname(target)
        os.makedirs(directory, exist_ok=True)
        latest = load_cache()
        latest.update(entries)
        if len(latest) > CACHE_LIMIT:
            latest = dict(list(latest.items())[-CACHE_LIMIT:])
        payload = {"version": 2, "entries": [[list(key), value] for key, value in latest.items()]}
        text = json.dumps(payload, separators=(",", ":"), sort_keys=True) + "\n"
        tmp = os.path.join(directory, ".theme-palette-%d-%s.tmp" % (os.getpid(), os.urandom(4).hex()))
        try:
            fd = os.open(tmp, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
            with os.fdopen(fd, "w", encoding="utf-8") as f:
                f.write(text)
                f.flush()
                os.fsync(f.fileno())
            os.replace(tmp, target)
            tmp = None
        finally:
            if tmp is not None:
                try:
                    os.unlink(tmp)
                except OSError:
                    pass
    except Exception:
        pass


cache_key = None
try:
    st = os.stat(path)
    cache_key = (
        os.fsencode(os.path.realpath(path)).hex(),
        str(st.st_mtime_ns), str(st.st_ctime_ns), str(st.st_size),
        str(st.st_ino), str(st.st_dev), method,
    )
except OSError:
    cache_key = None

entries = {}
if cache_key is not None:
    entries = load_cache()
    cached = entries.get(cache_key)
    if isinstance(cached, str):
        print(cached)
        sys.exit(0)

from PIL import Image

try:
    img = Image.open(path)
    # JPEG/MPO can decode directly at a reduced DCT scale instead of loading
    # every pixel of a 4K+ wallpaper just to compute a 100x100 palette.
    try:
        img.draft("RGB", (100, 100))
    except Exception:
        pass
    img = img.convert("RGB")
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
elif method in ("vibrant", "muted"):
    import colorsys
    palette = img.quantize(colors=8)
    score = score_vibrant if method == "vibrant" else score_muted
    choice = from_palette(palette, lambda cs: max(cs, key=score))
else:
    palette = img.quantize(colors=5)
    choice = from_palette(palette, lambda cs: cs[0])

if choice is None:
    print("no colours in image", file=sys.stderr)
    sys.exit(1)

result = "#%02X%02X%02X" % choice
if cache_key is not None:
    entries[cache_key] = result
    save_cache(entries)
print(result)
