#!/usr/bin/env python3
"""Assert what a captured GL frame contains, measured from the frame itself.

The earlier version pinned four pixels that happened to be the largest flat regions of one
capture. Those points stopped being true the moment the capture changed shape (the frame is now
written at device pixels, 1280x800 for a 640x400 window, and its margin is opaque), so every one
of them failed on a perfectly good frame -- the assertion had become a fingerprint of one
photograph instead of a statement about frames.

This version states the invariants a scene frame has and measures them:

  - structure: the frame is not a flat fill  (at least three quantised colour buckets each hold
    at least 2% of the pixels, and the largest holds no more than 90%),
  - content:   those buckets are actually different colours, not one gradient (two of the top
    three differ by at least 32 of 765 channel steps),
  - drawn:     the frame is mostly opaque (at least 50%), so a capture that read a blank or a
    fully transparent target is refused rather than described,
  - graded:     the image has real shading (at least 500 distinct colours), so a two-colour mask
    or a solid clear colour does not pass as a render.

A frame that passes says: something with more than one surface was drawn across the canvas.
It does not say the picture is right -- that is what the per-backend comparisons are for.

Usage:
    verify_gl_frame_pixels.py --image /tmp/gl-frame.png
    verify_gl_frame_pixels.py --self-test

Capture it with (packaged example, desktop GL):

    ./build/macosx/arm64/release/ya-runtime --ya-project=Example/HelloMaterial/HelloMaterial.yaproject \\
        --render-api=opengl --width=640 --height=400 --max-lifetime-seconds=40 --log-level=info \\
        --screenshot=/tmp/gl-frame.png --screenshot-frame=20 \\
        --screenshot-warmup-frames=10 --screenshot-settle-frames=10 \\
        --screenshot-target=presentation
"""
import argparse
from collections import Counter
from pathlib import Path
import sys

BUCKET_SHARE = 0.02
MAX_TOP_SHARE = 0.90
MIN_OPAQUE_SHARE = 0.50
MIN_UNIQUE_COLOURS = 500
MIN_BUCKET_DISTANCE = 32


def measure(image):
    """Everything the verdict needs, read off the frame: no expectation is built in."""
    import numpy as np

    pixels = np.asarray(image.convert("RGBA"), dtype=np.uint8).reshape(-1, 4)
    total = int(pixels.shape[0])
    unique = len(np.unique(pixels, axis=0))
    opaque = int((pixels[:, 3] == 255).sum())
    quantised = (pixels[:, :3] >> 4).astype(np.uint8)
    buckets = Counter(map(tuple, quantised.tolist()))
    return {
        "total": total,
        "unique": unique,
        "opaqueShare": opaque / total if total else 0.0,
        "buckets": buckets,
    }


def check(image):
    facts = measure(image)
    total = facts["total"]
    ranked = facts["buckets"].most_common()
    problems = []

    if total == 0:
        return facts, ["the image has no pixels"]
    if facts["unique"] < MIN_UNIQUE_COLOURS:
        problems.append(f"only {facts['unique']} distinct colours; a render has shading, a fill does not")
    if facts["opaqueShare"] < MIN_OPAQUE_SHARE:
        problems.append(f"{facts['opaqueShare']:.1%} of the frame is opaque; a blank or transparent "
                        "target was captured")

    shares = [(colour, count / total) for colour, count in ranked]
    structural = [(colour, share) for colour, share in shares if share >= BUCKET_SHARE]
    if len(structural) < 3:
        problems.append(f"{len(structural)} colour region(s) hold at least {BUCKET_SHARE:.0%} each; "
                        "a composed frame has at least three")
    elif shares and shares[0][1] > MAX_TOP_SHARE:
        problems.append(f"one colour covers {shares[0][1]:.1%} of the frame; that is a fill, not a scene")

    if len(structural) >= 2:
        def distance(lhs, rhs):
            return sum(abs(a - b) * 16 for a, b in zip(lhs, rhs))

        spread = max(distance(structural[0][0], other[0]) for other in structural[1:])
        if spread < MIN_BUCKET_DISTANCE:
            problems.append(f"the flat regions are within {spread} channel steps of each other; "
                            "that is one gradient, not multiple surfaces")
    return facts, problems


def self_test():
    from PIL import Image

    cases = []
    cases.append(("a flat black fill", Image.new("RGBA", (64, 64), (0, 0, 0, 255)), False))
    cases.append(("a transparent target", Image.new("RGBA", (64, 64), (0, 0, 0, 0)), False))
    two_tone = Image.new("RGBA", (64, 64), (0, 0, 0, 255))
    for x in range(32, 64):
        for y in range(64):
            two_tone.putpixel((x, y), (255, 255, 255, 255))
    cases.append(("two flat halves", two_tone, False))
    noise = Image.effect_noise((64, 64), 64).convert("RGBA")
    cases.append(("uniform noise", noise, False))

    failures = 0
    for label, image, should_pass in cases:
        _, problems = check(image)
        passed = not problems
        if passed != should_pass:
            failures += 1
            print(f"FAIL self-test {label}: expected {'pass' if should_pass else 'reject'}, "
                  f"got {'pass' if passed else 'reject'}")
        else:
            print(f"ok   self-test {label}: {'pass' if passed else 'reject'} ({problems[0][:70] if problems else ''})")
    return 1 if failures else 0


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--image", type=Path)
    parser.add_argument("--self-test", action="store_true")
    args = parser.parse_args()
    if args.self_test:
        return self_test()
    if args.image is None:
        parser.error("--image is required unless --self-test is given")

    from PIL import Image

    image = Image.open(args.image)
    facts, problems = check(image)
    ranked = facts["buckets"].most_common(3)
    summary = ", ".join(f"{colour} {count / facts['total']:.1%}" for colour, count in ranked)
    print(f"{args.image}: {image.size[0]}x{image.size[1]}, {facts['unique']} colours, "
          f"{facts['opaqueShare']:.1%} opaque, top regions: {summary}")
    if problems:
        for problem in problems:
            print(f"FAIL {problem}")
        print(f"frame rejected: {args.image}")
        return 1
    print(f"frame accepted: {args.image}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
