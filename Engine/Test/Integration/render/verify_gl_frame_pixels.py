#!/usr/bin/env python3
"""Assert the pixels of a captured HelloMaterial frame on the OpenGL backend.

Why these points, and why they are the truth rather than a guess:

The frame an automation capture produces on GL is deterministic: two runs of the same
command produce byte-identical PNGs (md5 4ad3a578044714d884f129b28f72c6f7). Measuring the
whole image instead of guessing at "where a corner ought to be" gives 98 054 opaque pixels
of 1 024 000 and 561 distinct colours, in a band that sits at y 331..610 for
--screenshot-target=presentation (y 189..468 for =viewport: exactly the blit's row flip).

The four points below are the three largest flat regions of that band plus one point in the
transparent margin, so the assertion says something specific about the frame:

  (357,364)  (30,29,28,255)   the largest flat region -- 62 445 pixels, the biggest single
                              colour in the frame, i.e. the surface the scene composes onto
  (327,366)  (0,0,0,255)      the second largest -- 18 043 pixels of opaque black
  (861,367)  (1,1,1,255)      a third distinct opaque region, 5 281 pixels
  (0,0)      (0,0,0,0)        the margin: the drawn area does NOT cover the canvas

Together they distinguish "a frame was produced" (three opaque regions with three different
colours) from "nothing was drawn" (uniform) and from "the capture read a blank texture"
(uniform transparent). A single point cannot tell those apart -- and the earlier four-corner
sample set in this lane landed in holes and reported "transparent" for a frame that had 98k
opaque pixels.

Usage:
    verify_gl_frame_pixels.py --image /tmp/gl-frame.png

Capture it with (packaged example, desktop GL):

    YA_RHI=opengl ./ya-runtime --ya-project=HelloMaterial/HelloMaterial.yaproject \
        --width=640 --height=400 --max-lifetime-seconds=40 --log-level=info \
        --screenshot=/tmp/gl-frame.png --screenshot-frame=20 \
        --screenshot-warmup-frames=10 --screenshot-settle-frames=10 \
        --screenshot-target=presentation
"""
import argparse
import sys
from pathlib import Path

# (name, x, y, expected RGBA, why this point)
POINTS = [
    ("largest flat region", 357, 364, (30, 29, 28, 255), "62 445 px, the biggest single colour in the frame"),
    ("opaque black band", 327, 366, (0, 0, 0, 255), "18 043 px, the second biggest region"),
    ("near-black region", 861, 367, (1, 1, 1, 255), "5 281 px, a third distinct opaque region"),
    ("canvas margin", 0, 0, (0, 0, 0, 0), "the drawn area does not cover the canvas"),
]


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--image", required=True, type=Path, help="captured PNG to assert")
    parser.add_argument("--tolerance", type=int, default=0, help="per-channel tolerance (default 0: exact)")
    args = parser.parse_args()

    from PIL import Image

    image = Image.open(args.image).convert("RGBA")
    pixels = image.load()
    width, height = image.size

    failures = 0
    for name, x, y, expected, why in POINTS:
        if x >= width or y >= height:
            print(f"FAIL {name:20s} ({x},{y}) is outside the {width}x{height} image -- {why}")
            failures += 1
            continue
        actual = pixels[x, y]
        delta = max(abs(a - b) for a, b in zip(actual, expected))
        if delta <= args.tolerance:
            print(f"ok   {name:20s} ({x:4d},{y:4d}) {actual} -- {why}")
        else:
            print(f"FAIL {name:20s} ({x:4d},{y:4d}) {actual} != {expected} (delta {delta}) -- {why}")
            failures += 1

    print(f"{len(POINTS) - failures}/{len(POINTS)} points matched in {args.image} ({width}x{height})")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
