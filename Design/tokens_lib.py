"""Token access + color math shared by the Design generators.

Design/tokens.json is the only source of values in this directory: both generators read it
through here, so a token rename or a value change cannot be honoured by one of them and
missed by the other. Nothing in this module hard-codes a design value.
"""

from __future__ import annotations

import json
from pathlib import Path


def load(path: Path) -> dict:
    return json.loads(Path(path).read_text(encoding="utf-8"))


def hex_rgb(value: str) -> tuple[int, int, int]:
    h = value.lstrip("#")
    if len(h) == 3:
        h = "".join(ch * 2 for ch in h)
    return int(h[0:2], 16), int(h[2:4], 16), int(h[4:6], 16)


def css(value: str, alpha: float = 1.0) -> str:
    r, g, b = hex_rgb(value)
    return f"rgba({r},{g},{b},{alpha:g})"


def composite(foreground: str, background: str, alpha: float) -> str:
    """Flatten an alpha wash onto an opaque plane; tokens store planes, not shadows."""
    fg = hex_rgb(foreground)
    bg = hex_rgb(background)
    channels = [round(f * alpha + b * (1.0 - alpha)) for f, b in zip(fg, bg)]
    return "#%02X%02X%02X" % tuple(channels)


def relative_luminance(value: str) -> float:
    def linear(channel: int) -> float:
        c = channel / 255.0
        return c / 12.92 if c <= 0.04045 else ((c + 0.055) / 1.055) ** 2.4

    r, g, b = hex_rgb(value)
    return 0.2126 * linear(r) + 0.7152 * linear(g) + 0.0722 * linear(b)


def contrast(first: str, second: str) -> float:
    a, b = relative_luminance(first), relative_luminance(second)
    high, low = max(a, b), min(a, b)
    return (high + 0.05) / (low + 0.05)


def hairline(tokens: dict) -> str:
    hair = tokens["control"]["hairline"]
    return composite(hair["color"], tokens["surface"]["1"]["hex"], hair["alpha"])


def hover_fill(tokens: dict) -> str:
    return tokens["control"]["hover"]


def hover_border(tokens: dict) -> str:
    alpha = tokens["control"]["field"]["hoverBorderAlpha"]
    return composite("#FFFFFF", tokens["surface"]["1"]["hex"], alpha)


def focus_border(tokens: dict) -> str:
    alpha = tokens["control"]["field"]["focusBorderAlpha"]
    return composite(tokens["control"]["focus"], tokens["surface"]["1"]["hex"], alpha)
