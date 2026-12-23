#!/usr/bin/env python3
"""Generate the Klass Zen toolbar icons."""
from pathlib import Path
from PIL import Image, ImageDraw

ROOT = Path(__file__).resolve().parent.parent
ICONS = ROOT / "icons"


def rounded(draw, box, radius, fill, outline=None, width=1):
    draw.rounded_rectangle(box, radius=radius, fill=fill, outline=outline, width=width)


def make_icon(size, transparent):
    scale = 4
    s = size * scale
    img = Image.new("RGBA", (s, s), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)

    margin = max(1, int(s * 0.06))
    radius = int(s * 0.24)
    accent = (73, 205, 255, 255) if transparent else (176, 114, 0, 255)
    border = (54, 150, 190, 255) if transparent else (126, 86, 20, 255)
    rounded(d, (margin, margin, s - margin, s - margin), radius, (24, 24, 26, 235), border, max(1, int(s * 0.04)))

    inner_margin = int(s * 0.22)
    inner = (inner_margin, inner_margin, s - inner_margin, s - inner_margin)
    inner_r = int(s * 0.12)
    if transparent:
        # Left half solid, right half translucent: a glass pane.
        rounded(d, inner, inner_r, accent)
        overlay = Image.new("RGBA", (s, s), (0, 0, 0, 0))
        od = ImageDraw.Draw(overlay)
        mid = s // 2
        od.rectangle((mid, 0, s, s), fill=(0, 0, 0, 0))
        # Clear the right half back to the dark base and paint a translucent strip.
        d.rectangle((mid, inner_margin, s - inner_margin, s - inner_margin), fill=(24, 24, 26, 235))
        od = ImageDraw.Draw(img)
        translucent = (73, 205, 255, 95)
        od.rectangle((mid, inner_margin, s - inner_margin, s - inner_margin), fill=translucent)
    else:
        # Solid slab: opaque mode.
        rounded(d, inner, inner_r, (60, 52, 36, 255))
        d.line((inner_margin + int(s * 0.06), inner_margin + int(s * 0.06), s - inner_margin - int(s * 0.06), s - inner_margin - int(s * 0.06)), fill=accent, width=max(2, int(s * 0.06)))
        d.line((s - inner_margin - int(s * 0.06), inner_margin + int(s * 0.06), inner_margin + int(s * 0.06), s - inner_margin - int(s * 0.06)), fill=border, width=max(2, int(s * 0.045)))

    img = img.resize((size, size), Image.Resampling.LANCZOS)
    return img


def main():
    ICONS.mkdir(parents=True, exist_ok=True)
    for state, transparent in (("on", True), ("off", False)):
        for size in (16, 32, 48, 96):
            make_icon(size, transparent).save(ICONS / f"icon-{state}-{size}.png")
    print("icons written to", ICONS)


if __name__ == "__main__":
    main()
