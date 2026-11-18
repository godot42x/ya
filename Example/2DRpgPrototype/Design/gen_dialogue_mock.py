#!/usr/bin/env python3
"""Dialogue screen mockups for 2DRpgPrototype.

Design intent: one coherent language for HUD, menus and dialogue -- dark parchment
panels, a single gold accent, hairline strokes. The project currently mixes three
languages (Kenney light buttons, dark slate panels, pixel-art scenes); this file is
where the one we want is written down and drawn.

Everything here is a DESIGN mock: it never runs in the engine and never becomes a
runtime format. The implemented values live in Content/UI/*.yaui.json; this decides
what they should be.
"""

from __future__ import annotations

import json
from pathlib import Path

HERE = Path(__file__).resolve().parent
TOKENS = json.loads((HERE / "tokens.json").read_text(encoding="utf-8"))

W, H = 1280, 720
SCHEME = TOKENS.get("defaultScheme", "daylight")
P = TOKENS["schemes"][SCHEME]
A = TOKENS["alpha"]
T = TOKENS["type"]
S = TOKENS["shape"]
L = TOKENS["layout"]


def esc(text: str) -> str:
    return text.replace("&", "&amp;").replace("<", "&lt;").replace(">", "&gt;")


def svg_frame(body: str, title: str) -> str:
    return f"""<svg xmlns="http://www.w3.org/2000/svg" width="{W}" height="{H}" viewBox="0 0 {W} {H}">
<defs>
  <linearGradient id="bg" x1="0" y1="0" x2="0" y2="1">
    <stop offset="0" stop-color="{P["canvas"]}"/><stop offset="1" stop-color="{P["panelAlt"]}"/>
  </linearGradient>
  <pattern id="grid" width="64" height="32" patternUnits="userSpaceOnUse">
    <path d="M0 0 L32 16 L64 0" fill="none" stroke="{P["stroke"]}" stroke-opacity="0.22"/>
  </pattern>
</defs>
<rect width="{W}" height="{H}" fill="url(#bg)"/>
<rect width="{W}" height="{H}" fill="url(#grid)"/>
<title>{esc(title)}</title>
{body}
</svg>"""


def panel(x: float, y: float, w: float, h: float) -> str:
    return (
        f'<rect x="{x}" y="{y}" width="{w}" height="{h}" rx="{S["radius"]}" '
        f'fill="{P["panel"]}" fill-opacity="{A["panel"]}" stroke="{P["stroke"]}" stroke-width="{S["stroke"]}"/>'
        f'<rect x="{x + S["stroke"]}" y="{y + S["stroke"]}" width="{w - 2 * S["stroke"]}" height="{h - 2 * S["stroke"]}" '
        f'rx="{max(0, S["radius"] - 1)}" fill="none" stroke="{P["accent"]}" stroke-opacity="0.18" stroke-width="{S["innerStroke"]}"/>'
    )


def accent_bar(x: float, y: float, h: float) -> str:
    return (f'<rect x="{x}" y="{y}" width="{S["accentBar"]}" height="{h}" rx="1.5" fill="{P["accent"]}"/>')


def portrait(x: float, y: float) -> str:
    size = S["portrait"]
    return (
        f'<rect x="{x}" y="{y}" width="{size}" height="{size}" rx="4" fill="{P["panelAlt"]}" '
        f'stroke="{P["stroke"]}" stroke-width="{S["innerStroke"]}"/>'
        f'<circle cx="{x + size / 2}" cy="{y + size * 0.38}" r="{size * 0.16}" fill="{P["muted"]}" fill-opacity="0.55"/>'
        f'<path d="M{x + size * 0.24} {y + size * 0.86} q{size * 0.26} -{size * 0.34} {size * 0.52} 0 '
        f'v{size * 0.14} h-{size * 0.52} z" fill="{P["muted"]}" fill-opacity="0.45"/>'
        f'<text x="{x + size / 2}" y="{y + size + 16}" text-anchor="middle" font-size="{T["caption"]}" '
        f'fill="{P["muted"]}" font-family="Georgia, serif">portrait</text>'
    )


def speaker_plate(x: float, y: float, name: str) -> str:
    w = L["speakerPlateWidth"]
    return (
        f'<rect x="{x}" y="{y}" width="{w}" height="34" rx="3" fill="{P["panelAlt"]}" stroke="{P["stroke"]}" stroke-width="1"/>'
        f'<text x="{x + 14}" y="{y + 23}" font-size="{T["speaker"]}" font-family="Georgia, serif" '
        f'letter-spacing="0.5" fill="{P["accent"]}">{esc(name)}</text>'
    )


def body_text(x: float, y: float, lines: list[str]) -> str:
    step = int(T["body"] * TOKENS["leading"]["body"])
    out = []
    for index, line in enumerate(lines):
        out.append(
            f'<text x="{x}" y="{y + index * step}" font-size="{T["body"]}" fill="{P["text"]}" '
            f'font-family="Georgia, serif">{esc(line)}</text>'
        )
    return "\n".join(out)


def choice_row(x: float, y: float, w: float, index: int, text: str, selected: bool) -> str:
    h = L["choiceRowHeight"]
    fill = P["panelAlt"] if selected else "none"
    stroke = P["accent"] if selected else P["stroke"]
    opacity = "1" if selected else "0.55"
    return (
        f'<rect x="{x}" y="{y}" width="{w}" height="{h}" rx="4" fill="{fill}" fill-opacity="{0.9 if selected else 0}" '
        f'stroke="{stroke}" stroke-opacity="{opacity}" stroke-width="1"/>'
        f'<text x="{x + 16}" y="{y + 25}" font-size="{T["choice"]}" font-family="Georgia, serif" '
        f'fill="{P["accent"] if selected else P["muted"]}">{index}.</text>'
        f'<text x="{x + 46}" y="{y + 25}" font-size="{T["choice"]}" font-family="Georgia, serif" '
        f'fill="{P["text"] if selected else P["muted"]}">{esc(text)}</text>'
    )


def dialogue_panel(speaker: str, lines: list[str], choices: list[str], selected: int, hint: str) -> str:
    pad = L["panelPadding"]
    margin_x = L["marginX"]
    panel_w = W - margin_x * 2
    rows_h = len(choices) * (L["choiceRowHeight"] + L["gap"]) + (L["gap"] if choices else 0)
    panel_h = 168 + rows_h
    x = margin_x
    y = H - L["marginBottom"] - panel_h

    parts = [panel(x, y, panel_w, panel_h), accent_bar(x + pad, y + pad, panel_h - pad * 2)]
    parts.append(portrait(x + pad + 8, y + pad))
    text_x = x + pad + S["portrait"] + 24
    parts.append(speaker_plate(text_x, y + pad, speaker))
    parts.append(body_text(text_x, y + pad + 62, lines))

    if choices:
        cy = y + pad + 62 + len(lines) * int(T["body"] * TOKENS["leading"]["body"]) + L["gap"]
        for index, choice in enumerate(choices, start=1):
            parts.append(choice_row(text_x, cy, panel_w - pad * 2 - (text_x - x), index, choice, index == selected))
            cy += L["choiceRowHeight"] + L["gap"]

    parts.append(
        f'<text x="{x + panel_w - pad}" y="{y + panel_h - 12}" text-anchor="end" font-size="{T["caption"]}" '
        f'fill="{P["muted"]}" font-family="Georgia, serif">{esc(hint)}</text>'
    )
    return "\n".join(parts)


STATES = {
    "dialogue-default": dict(
        speaker="Warden",
        lines=["The eastern gate will not hold past dusk.", "Say what you will, and say it quickly."],
        choices=[],
        selected=0,
        hint="Space · continue",
    ),
    "dialogue-choices": dict(
        speaker="Warden",
        lines=["The eastern gate will not hold past dusk."],
        choices=["Send the militia. The town can spare them.", "Seal the gate and fall back to the keep.",
                 "Ask what he is not telling me."],
        selected=2,
        hint="↑↓ · Enter · choose",
    ),
    "dialogue-narration": dict(
        speaker="Narrator",
        lines=["Rain had been falling since the first bell.",
               "By nightfall the road to the keep was gone."],
        choices=[],
        selected=0,
        hint="Space · continue",
    ),
}


def main() -> int:
    out = HERE / "mock"
    out.mkdir(exist_ok=True)
    for name, spec in STATES.items():
        svg = svg_frame(dialogue_panel(**spec), name)
        (out / f"{name}.svg").write_text(svg, encoding="utf-8")
        (out / f"{name}.html").write_text(
            f'<!DOCTYPE html><html><body style="margin:0;background:#0b0f0d">'
            f'<img src="{name}.svg" width="{W}" height="{H}"></body></html>', encoding="utf-8")
        print("wrote", out / f"{name}.svg")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
