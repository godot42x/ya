#!/usr/bin/env python3
"""Put the design mock-up and the engine frame of the same screen side by side.

The loop this closes: a design page (TSX) states intent, the engine renders the same
document (no window, no swapchain), and the two are compared at identical size. The
picture is the deliverable; the sampled colours are what makes it checkable, so a
regression shows up as a number instead of "it looks off".

Usage:
    ya_ui_compare.py <design.png|.html-screenshot.png> <engine.bmp> <out.png>
"""

from __future__ import annotations

import sys
from pathlib import Path

from PIL import Image, ImageDraw

# Absolute points in the 1280x720 frame, taken from the engine's own layout for this
# screen (plain panel fill, a speaker glyph, a body glyph, a choice row). They are
# pixels, not fractions: a fact sits where the document puts it.
SAMPLES = {
    "panel": (700, 500),
    "speaker": (196, 420),
    "body": (300, 470),
    "choice-row": (500, 588),
}


def load(path: str) -> Image.Image:
    image = Image.open(path).convert("RGB")
    return image


def sample(image: Image.Image) -> dict[str, tuple[int, int, int]]:
    pixels = image.load()
    out = {}
    for name, point in SAMPLES.items():
        # A 3x3 average: a single pixel can land on an antialiased edge and say nothing.
        acc = [0, 0, 0]
        for dx in (-1, 0, 1):
            for dy in (-1, 0, 1):
                pixel = pixels[point[0] + dx, point[1] + dy]
                for channel in range(3):
                    acc[channel] += pixel[channel]
        out[name] = tuple(v // 9 for v in acc)
    return out


def main() -> int:
    if len(sys.argv) < 4:
        print(__doc__)
        return 2
    design = load(sys.argv[1])
    engine = load(sys.argv[2])
    if design.size != engine.size:
        engine = engine.resize(design.size, Image.LANCZOS)

    width, height = design.size
    gap, header = 16, 28
    sheet = Image.new("RGB", (width * 2 + gap * 3, height + header + gap * 2), (24, 26, 30))
    sheet.paste(design, (gap, header + gap))
    sheet.paste(engine, (gap * 2 + width, header + gap))

    draw = ImageDraw.Draw(sheet)
    draw.text((gap + 4, 8), "design (TSX)", fill=(210, 214, 220))
    draw.text((gap * 2 + width + 4, 8), "engine (offscreen, no window)", fill=(210, 214, 220))

    for name, point in SAMPLES.items():
        for offset in (gap, gap * 2 + width):
            x = offset + point[0]
            y = header + gap + point[1]
            draw.ellipse((x - 5, y - 5, x + 5, y + 5), outline=(255, 96, 96), width=2)

    sheet.save(sys.argv[3])

    left, right = sample(design), sample(engine)
    print(f"{'fact':<12} {'design':<18} {'engine':<18} delta")
    worst = 0
    for name in SAMPLES:
        a, b = left[name], right[name]
        delta = max(abs(x - y) for x, y in zip(a, b))
        worst = max(worst, delta)
        print(f"{name:<12} {str(a):<18} {str(b):<18} {delta}")
    print(f"\nwrote {sys.argv[3]}  worst channel delta = {worst}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
