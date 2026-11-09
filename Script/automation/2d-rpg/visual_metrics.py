"""Shared RGB capture checks; run this module for known-good/bad/input tests."""
from __future__ import annotations

from PIL import Image
from world_text import changed_pixels


def validate_images(*images: Image.Image) -> None:
    if not images or any(image.mode != "RGB" or min(image.size) < 4 for image in images):
        raise ValueError("unsupported capture: need RGB images at least 4x4")
    if any(image.size != images[0].size for image in images):
        raise ValueError("unsupported capture: unequal dimensions")


def metrics(image: Image.Image) -> tuple[float, float]:
    validate_images(image)
    w, h = image.size
    pixels = list(image.crop((w // 4, h // 3, 3 * w // 4, 2 * h // 3)).getdata())
    return (sum(sum(p) for p in pixels) / (3.0 * len(pixels)),
            sum(max(p) - min(p) for p in pixels) / len(pixels))


def check_look(neutral: Image.Image, bright: Image.Image, gray: Image.Image) -> tuple[float, float, float, float]:
    validate_images(neutral, bright, gray)
    base, saturation = metrics(neutral)
    exposed, _ = metrics(bright)
    _, desaturated = metrics(gray)
    if base <= 5 or saturation <= 1:
        raise ValueError("unsupported look scene: neutral control lacks brightness or color")
    if exposed <= base * 1.15:
        raise AssertionError(f"exposure did not brighten ({base:.1f} -> {exposed:.1f})")
    if desaturated >= saturation * 0.5:
        raise AssertionError(f"grayscale did not desaturate ({saturation:.1f} -> {desaturated:.1f})")
    return base, exposed, saturation, desaturated


def check_fade(black: Image.Image, clear: Image.Image, stable: Image.Image) -> tuple[float, float]:
    validate_images(black, clear, stable)
    dark, _ = metrics(black)
    visible, _ = metrics(clear)
    if visible <= 5:
        raise ValueError("unsupported fade scene: clear control is dark")
    if changed_pixels(clear, stable) != 0:
        raise ValueError("unsupported fade scene: zero-input clear control changes")
    if dark > visible * 0.1:
        raise AssertionError(f"fade did not cover the scene ({visible:.1f} -> {dark:.1f})")
    return dark, visible


def selftest() -> None:
    neutral = Image.new("RGB", (12, 12), (100, 50, 0))
    bright = Image.new("RGB", (12, 12), (200, 100, 0))
    gray = Image.new("RGB", (12, 12), (50, 50, 50))
    black = Image.new("RGB", (12, 12))
    check_look(neutral, bright, gray)
    check_fade(black, neutral, neutral.copy())
    for bad in (lambda: check_look(neutral, neutral, gray),
                lambda: check_look(neutral, bright, neutral),
                lambda: check_fade(neutral, neutral, neutral.copy())):
        try:
            bad()
        except AssertionError:
            pass
        else:
            raise AssertionError("checker accepted a known-bad capture")
    for unsupported in (lambda: check_look(gray, bright, gray),
                        lambda: check_fade(black, neutral, bright),
                        lambda: check_fade(black, black, black),
                        lambda: validate_images(neutral, bright.resize((6, 6))),
                        lambda: validate_images(neutral.convert("L")),
                        lambda: validate_images(neutral.resize((1, 1)))):
        try:
            unsupported()
        except ValueError:
            pass
        else:
            raise AssertionError("checker accepted unsupported input")
    print("visual metrics selftest OK: known-good, known-bad, unsupported")


if __name__ == "__main__":
    selftest()
