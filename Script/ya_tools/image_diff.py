"""Read a screenshot, and compare two of them, with no third-party decoder.

Two jobs share one reader: report what a shot looks like (mean/max luminance), and say how
two shots differ (share of pixels changed, worst delta, the box those pixels live in). The
point is the exit code: a diff that only prints is a diff nobody can gate a run on.

Stdlib only (zlib + struct), so the answer does not depend on a machine having Pillow, and a
refusal is always a sentence about the file rather than a traceback from a decoder.
"""

from __future__ import annotations

import struct
import sys
import zlib
from dataclasses import dataclass
from pathlib import Path

SUPPORTED = "8-bit, non-interlaced, grayscale/RGB/RGBA"
_CHANNELS = {0: 1, 2: 3, 4: 2, 6: 4}
_SIGNATURE = b"\x89PNG\r\n\x1a\n"


class ImageError(ValueError):
    """A file this reader will not guess about: the message says which rule it broke."""


@dataclass(frozen=True)
class Image:
    width: int
    height: int
    channels: int
    # Row-major, channels bytes per pixel, alpha last when present.
    pixels: bytes

    @property
    def count(self) -> int:
        return self.width * self.height


@dataclass(frozen=True)
class Box:
    left: int
    top: int
    right: int
    bottom: int

    def __str__(self) -> str:
        return f"({self.left},{self.top})-({self.right},{self.bottom})"


@dataclass(frozen=True)
class Stats:
    mean: float
    maximum: float


@dataclass(frozen=True)
class Diff:
    width: int
    height: int
    changed: int
    total: int
    max_delta: float
    box: Box | None
    left: Stats
    right: Stats

    @property
    def ratio(self) -> float:
        return self.changed / self.total if self.total else 0.0


def _chunks(data: bytes):
    position = len(_SIGNATURE)
    while position < len(data):
        length = struct.unpack(">I", data[position:position + 4])[0]
        kind = data[position + 4:position + 8]
        body = data[position + 8:position + 8 + length]
        yield kind, body
        position += 12 + length
        if kind == b"IEND":
            return


def read_png(path: Path | str) -> Image:
    raw = Path(path).read_bytes()
    if not raw.startswith(_SIGNATURE):
        raise ImageError(f"{path}: not a PNG (signature mismatch)")
    header = None
    compressed = bytearray()
    for kind, body in _chunks(raw):
        if kind == b"IHDR":
            header = body
        elif kind == b"IDAT":
            compressed += body
    if header is None:
        raise ImageError(f"{path}: PNG has no IHDR chunk")
    width, height, depth, color, _, _, interlace = struct.unpack(">IIBBBBB", header)
    if depth != 8 or interlace != 0 or color not in _CHANNELS:
        raise ImageError(
            f"{path}: {depth}-bit color type {color} interlace {interlace}; this reader does {SUPPORTED}")
    channels = _CHANNELS[color]
    stride = width * channels
    try:
        unpacked = zlib.decompress(bytes(compressed))
    except zlib.error as error:
        raise ImageError(f"{path}: PNG image data does not decompress ({error})") from error
    if len(unpacked) != height * (stride + 1):
        raise ImageError(
            f"{path}: PNG image data is {len(unpacked)} bytes, expected {height * (stride + 1)}")
    return Image(width, height, channels, _unfilter(unpacked, height, stride, channels))


def _unfilter(raw: bytes, height: int, stride: int, channels: int) -> bytes:
    out = bytearray(height * stride)
    previous = bytearray(stride)
    position = 0
    for row in range(height):
        filter_kind = raw[position]
        position += 1
        line = bytearray(raw[position:position + stride])
        position += stride
        if filter_kind == 1:
            for index in range(channels, stride):
                line[index] = (line[index] + line[index - channels]) & 0xFF
        elif filter_kind == 2:
            for index in range(stride):
                line[index] = (line[index] + previous[index]) & 0xFF
        elif filter_kind == 3:
            for index in range(stride):
                left = line[index - channels] if index >= channels else 0
                line[index] = (line[index] + ((left + previous[index]) >> 1)) & 0xFF
        elif filter_kind == 4:
            for index in range(stride):
                left = line[index - channels] if index >= channels else 0
                up = previous[index]
                corner = previous[index - channels] if index >= channels else 0
                estimate = left + up - corner
                distance_left = abs(estimate - left)
                distance_up = abs(estimate - up)
                distance_corner = abs(estimate - corner)
                if distance_left <= distance_up and distance_left <= distance_corner:
                    nearest = left
                elif distance_up <= distance_corner:
                    nearest = up
                else:
                    nearest = corner
                line[index] = (line[index] + nearest) & 0xFF
        elif filter_kind != 0:
            raise ImageError(f"PNG row {row} uses unknown filter {filter_kind}")
        out[row * stride:(row + 1) * stride] = line
        previous = line
    return bytes(out)


def _luminance(image: Image, offsets) -> tuple[float, float, int]:
    total = 0.0
    maximum = 0.0
    for index in offsets:
        if image.channels >= 3:
            value = (0.2126 * image.pixels[index]
                     + 0.7152 * image.pixels[index + 1]
                     + 0.0722 * image.pixels[index + 2])
        else:
            value = float(image.pixels[index])
        total += value
        if value > maximum:
            maximum = value
    return total, maximum, image.count


def stats(image: Image) -> Stats:
    total, maximum, count = _luminance(image, range(0, len(image.pixels), image.channels))
    return Stats(total / count if count else 0.0, maximum)


def diff(left: Image, right: Image, threshold: float = 1.0) -> Diff:
    """Pixels count as changed when their luminance differs by more than threshold."""
    if (left.width, left.height) != (right.width, right.height):
        raise ImageError(
            "the two shots have different sizes: "
            f"{left.width}x{left.height} versus {right.width}x{right.height}. "
            "A screenshot's size comes from the window, so pin it (--width/--height) on both sides.")

    left_stats = stats(left)
    right_stats = stats(right)
    if left.pixels == right.pixels:
        return Diff(left.width, left.height, 0, left.count, 0.0, None, left_stats, right_stats)

    channels = left.channels
    changed = 0
    worst = 0.0
    left_edge = left.width
    top_edge = left.height
    right_edge = -1
    bottom_edge = -1
    for y in range(left.height):
        row = y * left.width
        for x in range(left.width):
            index = (row + x) * channels
            if channels >= 3:
                delta = abs(
                    (0.2126 * left.pixels[index] + 0.7152 * left.pixels[index + 1]
                     + 0.0722 * left.pixels[index + 2])
                    - (0.2126 * right.pixels[index] + 0.7152 * right.pixels[index + 1]
                       + 0.0722 * right.pixels[index + 2]))
            else:
                delta = abs(left.pixels[index] - right.pixels[index])
            if delta <= threshold:
                continue
            changed += 1
            if delta > worst:
                worst = delta
            left_edge = min(left_edge, x)
            top_edge = min(top_edge, y)
            right_edge = max(right_edge, x)
            bottom_edge = max(bottom_edge, y)
    box = Box(left_edge, top_edge, right_edge, bottom_edge) if changed else None
    return Diff(left.width, left.height, changed, left.count, worst, box, left_stats, right_stats)


def write_heatmap(path: Path | str, left: Image, right: Image, threshold: float = 1.0) -> None:
    """Write the delta as a grayscale PNG, so a diff can be looked at and not only counted."""
    if (left.width, left.height) != (right.width, right.height):
        raise ImageError("the two shots have different sizes; nothing to draw")
    channels = left.channels
    out = bytearray(left.width * left.height)
    for y in range(left.height):
        row = y * left.width
        for x in range(left.width):
            index = (row + x) * channels
            if channels >= 3:
                delta = abs(
                    (0.2126 * left.pixels[index] + 0.7152 * left.pixels[index + 1]
                     + 0.0722 * left.pixels[index + 2])
                    - (0.2126 * right.pixels[index] + 0.7152 * right.pixels[index + 1]
                       + 0.0722 * right.pixels[index + 2]))
            else:
                delta = abs(left.pixels[index] - right.pixels[index])
            out[row + x] = 0 if delta <= threshold else min(255, int(delta))
    Path(path).write_bytes(_png_gray(left.width, left.height, bytes(out)))


def _png_gray(width: int, height: int, gray: bytes) -> bytes:
    def chunk(kind: bytes, body: bytes) -> bytes:
        return (struct.pack(">I", len(body)) + kind + body
                + struct.pack(">I", zlib.crc32(kind + body) & 0xFFFFFFFF))

    rows = b"".join(b"\x00" + gray[y * width:(y + 1) * width] for y in range(height))
    return (_SIGNATURE
            + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 0, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(rows, 6))
            + chunk(b"IEND", b""))


def _synthetic(width: int, height: int, fill: int, patch: tuple[int, int, int, int] | None = None,
               patch_fill: int = 255) -> Image:
    pixels = bytearray([fill] * (width * height * 3))
    if patch is not None:
        left, top, right, bottom = patch
        for y in range(top, bottom + 1):
            for x in range(left, right + 1):
                index = (y * width + x) * 3
                pixels[index:index + 3] = bytes([patch_fill] * 3)
    return Image(width, height, 3, bytes(pixels))


def self_test() -> int:
    """Known-good must come back clean and known-bad must come back exact."""
    checks = 0

    def check(condition: bool, message: str) -> None:
        nonlocal checks
        checks += 1
        if not condition:
            raise ImageError(f"self-test failed: {message}")

    black = _synthetic(8, 6, 0)
    white = _synthetic(8, 6, 255)
    check(abs(stats(black).mean) < 1e-9, "a black shot has mean 0")
    check(abs(stats(white).mean - 255.0) < 1e-9, "a white shot has mean 255")

    identical = diff(black, _synthetic(8, 6, 0))
    check(identical.changed == 0 and identical.box is None, "identical shots differ in no pixel")
    check(identical.ratio == 0.0, "identical shots have ratio 0")

    patched = _synthetic(8, 6, 0, patch=(2, 1, 4, 3))
    patch_diff = diff(black, patched)
    check(patch_diff.changed == 9, f"a 3x3 patch changes 9 pixels, got {patch_diff.changed}")
    check(patch_diff.box == Box(2, 1, 4, 3), f"the box is the patch, got {patch_diff.box}")
    check(abs(patch_diff.max_delta - 255.0) < 1e-9, "the worst delta is full white")
    check(abs(patch_diff.ratio - 9 / 48) < 1e-9, "the ratio is patch over total")

    everything = diff(black, white)
    check(everything.changed == 48 and everything.ratio == 1.0, "black against white changes every pixel")

    faint = _synthetic(8, 6, 0, patch=(0, 0, 0, 0), patch_fill=2)
    check(diff(black, faint, threshold=1.0).changed == 1, "a delta of 2 is above threshold 1")
    check(diff(black, faint, threshold=2.0).changed == 0, "a delta of 2 is not above threshold 2")

    try:
        diff(black, _synthetic(9, 6, 0))
    except ImageError as error:
        check("8x6" in str(error) and "9x6" in str(error), "a size mismatch names both sizes")
    else:
        raise ImageError("self-test failed: a size mismatch was accepted")

    import tempfile

    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory)
        (root / "black.png").write_bytes(_png_gray(8, 6, bytes(48)))
        reread = read_png(root / "black.png")
        check((reread.width, reread.height, reread.channels) == (8, 6, 1), "a grayscale PNG reads back")
        check(abs(stats(reread).mean) < 1e-9, "the read-back shot is black")
        write_heatmap(root / "heat.png", black, patched)
        heat = read_png(root / "heat.png")
        check(stats(heat).maximum > 200, "the heatmap lights up where the shots differ")
        check(abs(stats(heat).mean - 9 * 255 / 48) < 1.0, "the heatmap is lit over the patch only")
        (root / "broken.png").write_bytes(b"not a png")
        try:
            read_png(root / "broken.png")
        except ImageError as error:
            check("not a PNG" in str(error), "a non-PNG is refused by name")
        else:
            raise ImageError("self-test failed: a non-PNG was accepted")

    print(f"image-diff self-test: {checks} checks passed")
    return checks


def describe(result: Diff) -> str:
    left = f"left mean={result.left.mean:.2f} max={result.left.maximum:.0f}"
    right = f"right mean={result.right.mean:.2f} max={result.right.maximum:.0f}"
    if result.changed == 0:
        return f"identical: {result.width}x{result.height}, {left}, {right}"
    share = 100.0 * result.ratio
    return (f"differs: {result.width}x{result.height}, {result.changed} px ({share:.3f}%), "
            f"max={result.max_delta:.1f}, box={result.box}, {left}, {right}")


def compare_paths(left_path, right_path, *, threshold: float = 1.0, max_ratio: float | None = None,
                  max_delta: float | None = None, heatmap=None, as_json: bool = False) -> int:
    """The whole command body: read, diff, say what happened, return an exit code."""
    import json

    try:
        left = read_png(left_path)
        right = read_png(right_path)
        result = diff(left, right, threshold)
        if heatmap:
            write_heatmap(heatmap, left, right, threshold)
    except ImageError as error:
        print(f"image-diff: {error}", file=sys.stderr)
        return 2

    if as_json:
        print(json.dumps({
            "left": {"path": str(left_path), "width": left.width, "height": left.height,
                     "channels": left.channels, "mean": round(result.left.mean, 3),
                     "max": round(result.left.maximum, 3)},
            "right": {"path": str(right_path), "width": right.width, "height": right.height,
                      "channels": right.channels, "mean": round(result.right.mean, 3),
                      "max": round(result.right.maximum, 3)},
            "changed": result.changed,
            "total": result.total,
            "ratio": result.ratio,
            "maxDelta": result.max_delta,
            "box": None if result.box is None else [result.box.left, result.box.top,
                                                    result.box.right, result.box.bottom],
        }, ensure_ascii=False))
    else:
        print(describe(result))

    over_ratio = max_ratio is not None and result.ratio > max_ratio
    over_delta = max_delta is not None and result.max_delta > max_delta
    if over_ratio or over_delta:
        if over_ratio:
            print(f"image-diff: {100 * result.ratio:.3f}% of pixels changed, budget {100 * max_ratio:.3f}%",
                  file=sys.stderr)
        if over_delta:
            print(f"image-diff: worst delta {result.max_delta:.1f} over budget {max_delta:.1f}",
                  file=sys.stderr)
        return 1
    return 0


def main(argv: list[str] | None = None) -> int:
    import argparse

    parser = argparse.ArgumentParser(prog="image-diff", description="Compare two PNG screenshots.")
    parser.add_argument("left", nargs="?")
    parser.add_argument("right", nargs="?")
    parser.add_argument("--max-ratio", type=float, default=None,
                        help="Fail when more than this share of pixels changed (0.005 = 0.5%%).")
    parser.add_argument("--max-delta", type=float, default=None,
                        help="Fail when any pixel differs by more than this luminance delta.")
    parser.add_argument("--threshold", type=float, default=1.0,
                        help="Luminance delta below which a pixel counts as unchanged (default 1.0).")
    parser.add_argument("--heatmap", help="Write the delta as a grayscale PNG here.")
    parser.add_argument("--json", action="store_true", help="Print one JSON document instead of a line.")
    parser.add_argument("--self-test", action="store_true", help="Check the reader and the diff against known images.")
    args = parser.parse_args(argv)

    if args.self_test:
        self_test()
        return 0
    if not args.left or not args.right:
        parser.error("two images are required unless --self-test is given")
    return compare_paths(args.left, args.right, threshold=args.threshold, max_ratio=args.max_ratio,
                         max_delta=args.max_delta, heatmap=args.heatmap, as_json=args.json)


if __name__ == "__main__":
    raise SystemExit(main())
