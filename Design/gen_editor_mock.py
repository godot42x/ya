#!/usr/bin/env python3
"""Generate the Inspector design sheets from Design/tokens.json.

Why a generator instead of a hand-drawn file: the point of this round is that ONE file decides
every value. The SVG sheets and the C++ theme fragment are both derived from tokens.json, so a
token change either shows up in both or the check fails (--check), and a reviewer can read a
sheet and know which token a pixel came from (every element carries data-token).

Usage:
    uv run --python 3.12 python Design/gen_editor_mock.py            # write SVG + PNG
    uv run --python 3.12 python Design/gen_editor_mock.py --check    # verify nothing is stale
    uv run --python 3.12 python Design/gen_editor_mock.py --no-png   # SVG only (no qlmanage)

Output: Design/mock/inspector-{default,hover,selected}.svg, inspector-default@2x.svg, and a PNG
next to each when qlmanage is available. The PNG is review convenience, never a build input.
"""

from __future__ import annotations

import argparse
import json
import shutil
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

import tokens_lib as T
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "Script"))  # Script/, home of ya_cli.launch
from ya_tools import launch  # the one place this tooling records a child process

DESIGN = Path(__file__).resolve().parent
MOCK = DESIGN / "mock"
HEADER = "generated from Design/tokens.json by Design/gen_editor_mock.py - do not edit"

W, H = 380.0, 800.0
STATES = ("default", "hover", "selected", "empty", "drop-valid", "drop-invalid")


def esc(value: str) -> str:
    return value.replace("&", "&amp;").replace("<", "&lt;").replace(">", "&gt;")


def token_attr(name: str | None, note: str | None = None) -> str:
    out = ""
    if name:
        out += ' data-token="' + name + '"'
    if note:
        out += ' data-note="' + note.replace('"', "'") + '"'
    return out


class Sheet:
    def __init__(self, tokens: dict, state: str, scale: int) -> None:
        self.t = tokens
        self.state = state
        self.scale = scale
        self.parts: list[str] = []
        self.defs: list[str] = []
        self.layout: dict[str, list[float]] = {}

    # --- primitives ---------------------------------------------------------------------
    def rect(self, x, y, w, h, fill, *, r=0.0, stroke=None, sw=0.0, token=None, note=None, opacity=None):
        attrs = ' x="%.2f" y="%.2f" width="%.2f" height="%.2f" fill="%s"' % (x, y, w, h, fill)
        if r:
            attrs += ' rx="%.2f"' % r
        if stroke:
            attrs += ' stroke="%s" stroke-width="%.2f"' % (stroke, sw)
        if opacity is not None:
            attrs += ' opacity="%s"' % opacity
        self.parts.append("<rect" + attrs + token_attr(token, note) + "/>")

    def text(self, x, y, body, size, color, *, weight=400, anchor="start", token=None, note=None, spacing=None):
        attrs = ' x="%.2f" y="%.2f" font-size="%s" fill="%s" font-weight="%d" text-anchor="%s"' % (
            x, y, size, color, weight, anchor)
        if spacing:
            attrs += ' letter-spacing="%s"' % spacing
        self.parts.append("<text" + attrs + token_attr(token, note) + ">" + esc(body) + "</text>")

    def rule(self, x, y, w, color, sw):
        self.parts.append('<line x1="%.2f" y1="%.2f" x2="%.2f" y2="%.2f" stroke="%s" stroke-width="%.2f"/>'
                          % (x, y, x + w, y, color, sw))

    # --- geometry helpers ---------------------------------------------------------------
    def surface(self, key: str) -> str:
        return self.t["surface"][key]["hex"]

    def size(self, key: str) -> float:
        return self.t["text"]["size"][key]

    def weight(self, key: str) -> int:
        return self.t["text"]["weight"][key]

    def ink(self, key: str) -> str:
        return self.t["text"]["color"][key]

    def space(self, step: str) -> float:
        return self.t["spacing"][step]

    def row_h(self, key: str = "body") -> float:
        return self.t["control"]["rowHeight"][key]

    def text_y(self, top: float, height: float, size: float) -> float:
        return top + height / 2.0 + size * 0.35

    # --- components ---------------------------------------------------------------------
    def label(self, x, y, height, body, size_token="small", color_token="secondary", indent=0.0):
        self.text(x + indent, self.text_y(y, height, self.size(size_token)), body,
                  self.size(size_token), self.ink(color_token),
                  token="text.size.%s+text.color.%s" % (size_token, color_token))

    def mark(self, key: str, x, y, w, h) -> None:
        """Record an element rect in pt for the review sheet + the pixel assertions."""
        self.layout[key] = [round(float(x), 2), round(float(y), 2), round(float(w), 2), round(float(h), 2)]

    def clip(self, x, y, w, h) -> str:
        """A clip region per element: the sheet must show what the renderer will do (cut/… at the
        edge), not an overflowing SVG that only looks wrong here."""
        name = "clip-%d" % len(self.defs)
        self.defs.append('<clipPath id="%s"><rect x="%.2f" y="%.2f" width="%.2f" height="%.2f"/></clipPath>'
                         % (name, x, y, w, h))
        return name

    def field(self, x, y, w, body, *, h=None, state="idle", size_token="body", align_left=4.0,
              chip=None, clipped=False, chip_size=16.0):
        h = self.row_h() if h is None else h
        hair = T.hairline(self.t)
        fill = self.surface("1")
        stroke = hair
        sw = self.t["control"]["hairline"]["width"]
        note = None
        if state == "hover":
            fill = self.t["control"]["hover"]
            stroke = T.hover_border(self.t)
            note = "hover: control.hover + lifted hairline"
        elif state == "focus":
            stroke = T.focus_border(self.t)
            note = "focus: control.focus edge, plane unchanged"
        elif state == "selected":
            fill = self.t["control"]["selected"]
            note = "selected: control.selected wash"
        token = "control.selected" if state == "selected" else "surface.1"
        self.rect(x, y, w, h, fill, r=self.t["control"]["radius"]["field"], stroke=stroke, sw=sw,
                  token=token, note=note)
        text_x = x + align_left
        if chip:
            chip_size = min(chip_size, h - 6.0)
            self.rect(x + 3.0, y + (h - chip_size) / 2.0, chip_size, chip_size, chip, r=2.0,
                      token="control.asset.chip",
                      note="inline preview replaces the reserved 64pt block")
            text_x = x + 3.0 + chip_size + 5.0
        clip_name = self.clip(x + 2.0, y, w - 4.0, h) if clipped else None
        if clip_name:
            self.parts.append('<g clip-path="url(#%s)">' % clip_name)
        if clipped:
            # Draw the value as the renderer will: the ellipsis is a glyph the text layer appends
            # when the measured string exceeds the slot, and everything after it is gone.
            keep = int((w - (text_x - x) - 14.0) / (self.size(size_token) * 0.52))
            body = body[:max(4, keep)] + "…"
        self.text(text_x, self.text_y(y, h, self.size(size_token)), body,
                  self.size(size_token), self.ink("primary"), token="text.color.primary",
                  note="control.text.overflow=ellipsis" if clipped else None)
        if clip_name:
            self.parts.append("</g>")

    def header(self, x, y, w, title, *, right_button=None, state="idle"):
        h = self.row_h("header")
        fill = self.surface("2")
        note = "component header: surface.2, no border"
        if state == "hover":
            fill = T.composite(self.t["control"]["hover"], self.surface("2"), 0.55)
            note = "component header hover: control.hover wash over surface.2"
        self.rect(x, y, w, h, fill, r=self.t["control"]["radius"]["header"], token="surface.2", note=note)
        self.text(x + 10.0, self.text_y(y, h, self.size("caption")), "▾", self.size("caption"),
                  self.ink("tertiary"), token="text.color.tertiary")
        self.text(x + 24.0, self.text_y(y, h, self.size("caption")), title.upper(),
                  self.size("caption"), self.ink("primary"), weight=self.weight("medium"),
                  token="control.header", note="11pt medium uppercase, no border")
        if right_button:
            bh = h - 8.0
            bw = 46.0
            bx = x + w - bw - 6.0
            self.rect(bx, y + 4.0, bw, bh, self.surface("1"), r=self.t["control"]["radius"]["field"],
                      stroke=T.hairline(self.t), sw=self.t["control"]["hairline"]["width"],
                      token="surface.1", note="header action: quiet fill, hairline")
            danger = self.t["control"]["danger"]
            hovered = self.state == "hover"
            ink = danger["color"] if hovered else self.ink(danger["idleColorToken"])
            self.text(bx + bw / 2.0, self.text_y(y + 4.0, bh, self.size("caption")),
                      right_button.upper(), self.size("caption"), ink, anchor="middle",
                      weight=self.weight("medium"),
                      token="control.danger" if hovered else "text.color.secondary",
                      note="destructive: quiet ink, danger only on hover (never accent)")
        return h

    def group(self, key, x, y, w, title, indent=0.0):
        """Second-level group: a surface.1 strip.

        It must RISE with the same language as the level-1 header. A group row with no fill
        dropped onto surface.0 read as a hole under the header (it is the only row in the sheet
        that would sit darker than the fields it owns), which is why the token says surface.1.
        """
        cfg = self.t["control"]["group"]
        h = self.row_h()
        self.mark("group." + key, x + indent - 6.0, y, w - indent + 6.0, h)
        self.rect(x + indent - 6.0, y, w - indent + 6.0, h, self.surface("1"),
                  r=self.t["control"]["radius"]["field"], token=cfg["surface"],
                  note="level-2 group strip: same direction as the level-1 header, one step quieter")
        size_token = cfg["fontSizeToken"]
        self.text(x + 2.0 + indent, self.text_y(y, h, self.size("caption")), "▾",
                  self.size("caption"), self.ink("tertiary"), token="text.color.tertiary")
        self.text(x + 16.0 + indent, self.text_y(y, h, self.size(size_token)), title,
                  self.size(size_token), self.ink(cfg["colorToken"]),
                  token="text.size.%s+text.color.%s" % (size_token, cfg["colorToken"]),
                  note="level-2 group label: 12pt, not 11pt caption")
        return h

    def asset_block(self, x, y, w, *, state, indent=0.0) -> float:
        """Texture Ref: a 56pt preview, a two-line path block, and the actions - one height always.

        Filled and empty must agree to the point (112pt). The baseline reserved 120pt for the
        FILLED case and a different height for the empty one, so the panel moved whenever a slot
        gained or lost a texture; a design that repeats that is not worth shipping.
        """
        chip = self.t["control"]["assetChip"]
        drop = self.t["control"]["dropTarget"]
        clear = self.t["control"]["clearAffordance"]
        meta_h = self.row_h()
        gap = self.t["spacing"]["2"]
        actions_h = self.row_h()
        chip_size = float(chip["size"])
        radius = float(chip["radius"])
        hair = T.hairline(self.t)
        hair_w = self.t["control"]["hairline"]["width"]
        left = x + indent
        right = x + w
        block_top = y
        empty = state == "empty"
        dragging = state in ("drop-valid", "drop-invalid")

        self.text(left, self.text_y(y, meta_h, self.size("small")), "Texture Ref",
                  self.size("small"), self.ink("secondary"),
                  token="text.size.small+text.color.secondary")
        meta = "None" if empty else "2048 x 2048 . KTX2 . 2.0 MB"
        self.text(right, self.text_y(y, meta_h, self.size("caption")), meta,
                  self.size("caption"), self.ink("tertiary"), anchor="end",
                  token="text.size.caption+text.color.tertiary",
                  note="dimensions/format: the second line the review asked for")
        y += meta_h + gap

        if dragging:
            cfg = drop["active"] if state == "drop-valid" else drop["invalid"]
            # The wash sits UNDER the row content (a tint drawn on top would wash out the preview
            # and the sentence that explains the drop). The 1pt edge is the loud part.
            tint = T.composite(cfg["color"], self.surface("0"), cfg["tintAlpha"] * 2.0)
            self.rect(left - 2.0, y - 2.0, right - left + 4.0, chip_size + gap + actions_h + 4.0,
                      tint, r=radius + 2.0, stroke=cfg["color"], sw=cfg["width"],
                      token="control.dropTarget." + ("active" if state == "drop-valid" else "invalid"),
                      note=cfg["note"])

        if empty:
            idle = drop["idle"]
            edge = T.composite(idle["color"], self.surface("0"), idle["alpha"])
            self.parts.append(
                '<rect x="%.2f" y="%.2f" width="%.2f" height="%.2f" rx="%.2f" fill="none" stroke="%s" '
                'stroke-width="%.2f" stroke-dasharray="4 4" data-token="control.dropTarget.idle"/>'
                % (left, y, right - left, chip_size, radius, edge, idle["width"]))
            caption = ("Drag a texture here or Browse")
            self.text((left + right) / 2.0, self.text_y(y, chip_size, self.size("small")), caption,
                      self.size("small"), self.ink("secondary"), anchor="middle",
                      token="control.dropTarget.idle")
        else:
            self.rect(left, y, chip_size, chip_size, "#8A6F5A", r=radius, stroke=hair, sw=hair_w,
                      token="control.assetChip",
                      note="56pt preview: the baseline's 64pt thumbnail is information, not decoration")
            # No idle dashed frame on a FILLED slot. In a dense Inspector a dashed loop around
            # every asset row is permanent noise: against the hairline it reads as a rendering
            # artefact, and it competes with the preview for attention. The droppable story is
            # told where it is needed - hover shows Replace + clear, a drag shows the accent edge -
            # while an EMPTY slot keeps its dashed zone, because there the dashes are the only
            # thing saying "something goes here" and there is no content to compete with.
            if dragging:
                # The preview stays: it is what the drop would REPLACE. The sentence goes where
                # the path was, so the slot says what the release will do without losing context.
                bounty = self.t["control"]["accent"] if state == "drop-valid" else drop["invalid"]["color"]
                self.text(left + chip_size + self.space("3"),
                          self.text_y(y, 22.0, self.size("body")),
                          "Release to assign" if state == "drop-valid" else "Textures only",
                          self.size("body"), bounty,
                          token="control.dropTarget." + ("active" if state == "drop-valid" else "invalid"),
                          note="the slot says what the release will do, and what it refuses")
            if state == "hover":
                overlay = T.composite("#000000", "#8A6F5A", 0.55)
                self.rect(left, y, chip_size, chip_size, overlay, r=radius, token="control.assetChip",
                          note="replace affordance: the preview states what dropping would do")
                self.text(left + chip_size / 2.0, self.text_y(y, chip_size, self.size("caption")),
                          "Replace", self.size("caption"), self.ink("primary"), anchor="middle",
                          token="text.color.primary")
                if True:
                    size = float(clear["size"])
                    cx, cy = left + chip_size - size / 2.0 - 1.0, y + size / 2.0 + 1.0
                    self.rect(cx - size / 2.0, cy - size / 2.0, size, size, self.surface("2"),
                              r=float(clear["radius"]), stroke=clear["ink"], sw=hair_w,
                              token="control.clearAffordance", note="hover-only clear")
                    self.text(cx, self.text_y(cy - size / 2.0, size, self.size("caption")), "x",
                              self.size("caption"), clear["ink"], anchor="middle",
                              token="control.clearAffordance")

            if dragging:
                text_w = 0.0
                path = ""
            else:
                text_x = left + chip_size + self.space("3")
                text_w = right - text_x
                path = "Engine/ThirdParty/Vulkan-Samples/Content/Textures/albedo_basecolor.ktx2"
            if not dragging:
                clip_name = self.clip(text_x, y + 1.0, text_w - 8.0, 24.0)
                keep = int((text_w - 8.0) / (self.size("body") * 0.52))
                self.parts.append('<g clip-path="url(#%s)">' % clip_name)
                self.text(text_x, self.text_y(y, 22.0, self.size("body")), path[:keep] + "…",
                          self.size("body"), self.ink("primary"), token="text.color.primary",
                          note="control.text.overflow=ellipsis over the full block width")
                self.parts.append("</g>")
                self.text(text_x, self.text_y(y + 24.0, 22.0, self.size("caption")),
                          "sRGB . imported 2026-10-24", self.size("caption"),
                          self.ink("tertiary"), token="text.size.caption+text.color.tertiary",
                          note="second line: what the size/format line above does not already say")
        y += chip_size + gap

        button_w = 64.0
        bx = right - (button_w * 2.0 + gap)
        for index, caption in enumerate(("Browse", "Show")):
            bw = button_w if index == 0 else 48.0
            x0 = bx + index * (button_w + gap)
            self.rect(x0, y, bw, actions_h, self.surface("1"), r=self.t["control"]["radius"]["field"],
                      stroke=hair, sw=hair_w, token="surface.1",
                      note="action button: field plane + hairline, no shadow")
            self.text(x0 + bw / 2.0, self.text_y(y, actions_h, self.size("small")), caption,
                      self.size("small"), self.ink("secondary"), anchor="middle",
                      token="text.color.secondary")
        self.mark("row.textureRef", left, block_top, right - left,
                  meta_h + gap + chip_size + gap + actions_h)
        self.mark("row.textureMeta", left, block_top, right - left, meta_h)
        self.mark("row.texturePath", left, block_top + meta_h + gap, right - left, chip_size)
        self.mark("row.textureButtons", bx, block_top + meta_h + gap + chip_size + gap,
                  button_w * 2.0 + gap, actions_h)
        return meta_h + gap + chip_size + gap + actions_h

    def checkbox(self, x, y, w, label, checked=True):
        h = self.row_h()
        self.label(x, y, h, label)
        box = 14.0
        by = y + (h - box) / 2.0
        self.rect(x + w - box, by, box, box, self.surface("1"), r=2.0,
                  stroke=T.hairline(self.t), sw=self.t["control"]["hairline"]["width"],
                  token="surface.1", note="checkbox: field plane + hairline")
        if checked:
            self.parts.append('<path d="M %.2f %.2f l %.2f %.2f l %.2f %.2f" fill="none" stroke="%s" '
                              'stroke-width="1.6" stroke-linecap="round" stroke-linejoin="round" data-token="control.accent"/>'
                              % (x + w - box + 3.2, by + 7.2, 3.0, 3.2, 5.6, -6.6, self.t["control"]["accent"]))
        return h

    # --- the sheet ----------------------------------------------------------------------
    def build(self) -> str:
        hair = T.hairline(self.t)
        inset = self.t["control"]["inset"]["panel"]
        label_w = self.t["control"]["labelColumn"]
        gap = self.t["spacing"]["2"]
        content_w = W - inset * 2.0
        value_w = content_w - label_w - gap
        value_x = inset + label_w + gap
        section = self.t["control"]["sectionSpacing"]
        y = inset

        self.rect(0, 0, W, H, self.surface("0"), token="surface.0",
                  note="Inspector body plane; inset control.inset.panel=%gpt both sides" % inset)
        note = "%s state; tokens: %s" % (self.state, "Design/tokens.json")
        self.rect(W - 6.0, inset, 2.0, 40.0, self.surface("2"), r=1.0, token="control.accent",
                  note=note)

        # Identity rows.
        self.label(inset, y, self.row_h(), "ID")
        self.mark("row.id", inset, y, content_w, self.row_h())
        self.text(value_x, self.text_y(y, self.row_h(), self.size("body")), "280",
                  self.size("body"), self.ink("primary"), token="text.color.primary",
                  note="value without a face: plain text is a value, not an input")
        y += self.row_h() + gap

        self.label(inset, y, self.row_h(), "Name")
        self.mark("row.name", inset, y, content_w, self.row_h())
        self.field(value_x, y, value_w, "Sponza_vase_round_0")
        y += self.row_h() + section

        # Transform component.
        self.mark("header.transform", inset, y, content_w, self.row_h("header"))
        y += self.header(inset, y, content_w, "TransformComponent") + gap
        for row_label, vector in (("Position", ("0.00", "0.00", "0.00")),
                                  ("Rotation", ("90.00", "0.00", "0.00")),
                                  ("Scale", ("1.00", "1.00", "1.00"))):
            self.mark("row." + row_label.lower(), inset, y, content_w, self.row_h())
            self.label(inset, y, self.row_h(), row_label)
            cell = (value_w - gap * 2.0) / 3.0
            for index, value in enumerate(vector):
                self.field(value_x + index * (cell + gap), y, cell, value, align_left=cell / 2.0)
            y += self.row_h() + gap
        y += section - gap

        # Material component.
        self.mark("header.material", inset, y, content_w, self.row_h("header"))
        y += self.header(inset, y, content_w, "PBRMaterialComponent", right_button="Remove",
                         state="hover" if self.state == "hover" else "idle")
        y += self.t["control"]["group"]["topSpacing"]
        # + gap: a strip and the field under it must not share a pixel row. Omitting this is
        # exactly the regression the overlap invariant now catches.
        y += self.group("params", inset, y, content_w, "Params", indent=self.space("3")) + gap
        indent = self.space("3")
        for row_label in ("Metallic", "Roughness", "Ao"):
            value = {"Metallic": "0.59", "Roughness": "0.90", "Ao": "1.00"}[row_label]
            marked = row_label == "Metallic"
            state = "idle"
            if marked and self.state in ("hover", "selected"):
                state = self.state
            row_h = self.row_h()
            # The wash goes UNDER the row content, not over it: it marks the row, it does not
            # paint on the label.
            if marked and state == "selected":
                # Selection belongs to the ROW (label column included), so the wash spans the row
                # and the accent bar marks its leading edge. Hover does NOT get the accent: a
                # wash that means "you are on it" must not look like "this is the chosen one".
                self.rect(inset + indent - 6.0, y, content_w - indent + 6.0, row_h,
                          self.t["control"]["selected"], r=2.0, token="control.selected",
                          note="selected row wash spans the label too")
                self.rect(inset + indent - 6.0, y, 2.0, row_h, self.t["control"]["accent"], r=1.0,
                          token="control.accent", note="selected marker")
            elif marked and state == "hover":
                self.rect(inset + indent - 6.0, y, content_w - indent + 6.0, row_h,
                          self.t["control"]["hover"], r=2.0, token="control.hover",
                          note="hover row wash: one step, no accent")
            self.mark("row." + row_label.lower(), inset + indent, y, content_w - indent, row_h)
            self.label(inset + indent, y, row_h, row_label)
            self.field(value_x, y, value_w, value,
                       state=state, align_left=value_w / 2.0)
            y += row_h + gap

        # Albedo row: swatch + three channels, no border on the row itself.
        self.mark("row.albedo", inset + indent, y, content_w - indent, self.row_h())
        self.label(inset + indent, y, self.row_h(), "Albedo")
        swatch = 22.0
        self.rect(value_x, y, swatch, swatch, "#8A6F5A", r=self.t["control"]["radius"]["field"],
                  stroke=hair, sw=self.t["control"]["hairline"]["width"],
                  token="surface.1", note="colour swatch: the only filled chip on the row")
        cell = (value_w - swatch - gap * 3.0) / 3.0
        for index, (channel, value) in enumerate((("R", "1.00"), ("G", "1.00"), ("B", "1.00"))):
            x = value_x + swatch + gap + index * (cell + gap)
            self.rect(x, y, cell, swatch, self.surface("1"), r=self.t["control"]["radius"]["field"],
                      stroke=hair, sw=self.t["control"]["hairline"]["width"], token="surface.1")
            self.text(x + 6.0, self.text_y(y, swatch, self.size("caption")), channel,
                      self.size("caption"), self.ink("tertiary"), token="text.color.tertiary")
            self.text(x + cell - 6.0, self.text_y(y, swatch, self.size("small")), value,
                      self.size("small"), self.ink("primary"), anchor="end", token="text.color.primary")
        y += swatch + section

        # Asset group. The block owns its own label row: the path gets the whole block width
        # instead of the 213pt value column, which is what forced one clipped line before.
        y += self.group("albedoSlot", inset, y, content_w, "Albedo Slot",
                        indent=self.space("3")) + gap
        y += self.asset_block(inset, y, content_w, state=self.state, indent=indent) + section

        # Enable + halves.
        self.mark("row.enable", inset + indent, y, content_w - indent, self.row_h())
        self.checkbox(inset + indent, y, content_w - indent, "Enable")
        y += self.row_h() + gap
        half = (value_w - gap) / 2.0
        for row_label, values in (("Uv Scale", ("1.00", "-1.00")), ("Uv Offset", ("0.00", "1.00"))):
            self.mark("row." + ("uvScale" if row_label == "Uv Scale" else "uvOffset"),
                      inset + indent, y, content_w - indent, self.row_h())
            self.label(inset + indent, y, self.row_h(), row_label)
            for index, value in enumerate(values):
                self.field(value_x + index * (half + gap), y, half, value, align_left=half / 2.0)
            y += self.row_h() + gap

        # Review watermark: on the SHEET only. It names the state and the DPR so a reviewer can
        # tell four files apart, and it must never be imitated by product code (nothing in the
        # editor draws a provenance line; the SVG metadata already carries the same facts).
        self.rule(inset, H - 34.0, content_w, hair, self.t["control"]["hairline"]["width"])
        self.text(inset, H - 16.0,
                  "design sheet | %gx%g pt | %s | DPR %d" % (W, H, self.state, self.scale),
                  self.size("caption"), self.ink("tertiary"), token="text.color.tertiary",
                  note="review watermark; not product chrome")
        return self.wrap()

    def layout_after_build(self) -> dict:
        self.build()
        return dict(sorted(self.layout.items()))

    def wrap(self) -> str:
        width = W * self.scale
        height = H * self.scale
        meta = {
            "generator": "Design/gen_editor_mock.py",
            "source": "Design/tokens.json",
            "state": self.state,
            "dpr": self.scale,
            "unit": "pt",
            "size_pt": [W, H],
            "surfaces": {k: v["hex"] for k, v in self.t["surface"].items()},
            "text": {"sizes": self.t["text"]["size"], "colors": self.t["text"]["color"]},
            "control": {"rowHeight": self.t["control"]["rowHeight"],
                        "labelColumn": self.t["control"]["labelColumn"],
                        "inset": self.t["control"]["inset"]["panel"]},
            "hairline": {"pt": self.t["control"]["hairline"]["width"],
                         "devicePx": "max(1, round(0.5 * dpr))"},
        }
        head = [
            '<?xml version="1.0" encoding="UTF-8"?>',
            "<!-- " + HEADER + " -->",
            '<svg xmlns="http://www.w3.org/2000/svg" width="%g" height="%g" viewBox="0 0 %g %g" '
            'font-family="Inter, -apple-system, Segoe UI, Helvetica Neue, sans-serif">'
            % (width, height, W, H),
            "  <title>Inspector " + self.state + " (tokens: Design/tokens.json)</title>",
            "  <metadata>" + esc(json.dumps(meta, ensure_ascii=False)) + "</metadata>",
        ]
        defs = ["  <defs>"] + ["    " + entry for entry in self.defs] + ["  </defs>"] if self.defs else []
        foot = ["</svg>", ""]
        return "\n".join(head + defs + ["  " + part for part in self.parts] + foot)


def rasterize(svg: Path, width_px: int, height_px: int, tmp: Path) -> bool:
    """PNG for review only. Two backends, neither required, neither a build input.

    resvg renders at the exact pixel size (the SVG's own pt geometry x DPR), which is what makes a
    PNG comparable with a screenshot. qlmanage is always present on macOS but resamples into a
    square box, so it is only the fallback. With neither, the SVG is still the deliverable.
    """
    target = MOCK / (svg.stem + ".png")
    try:
        import resvg_py  # optional: uv run --with resvg-py python Design/gen_editor_mock.py

        data = bytes(resvg_py.svg_to_bytes(svg_path=str(svg), width=width_px, height=height_px))
        target.write_bytes(data)
        return True
    except Exception:  # noqa: BLE001 - absent backend is not an error
        pass
    qlmanage = shutil.which("qlmanage")
    if not qlmanage:
        return False
    out_dir = tmp / "png"
    out_dir.mkdir(exist_ok=True)
    result = launch.run([qlmanage, "-t", "-s", str(max(width_px, height_px)), "-o", str(out_dir),
                             str(svg)], capture_output=True, text=True)
    produced = out_dir / (svg.name + ".png")
    if result.returncode != 0 or not produced.exists():
        print("note: no PNG for %s (install resvg-py or qlmanage): %s"
              % (svg.name, result.stderr.strip()[:120]), file=sys.stderr)
        return False
    shutil.copyfile(produced, target)
    return True


BAND_PREFIXES = ("row.", "group.", "header.")
BAND_EPSILON = 0.01


def contains(outer: list[float], inner: list[float]) -> bool:
    return (inner[0] >= outer[0] and inner[1] >= outer[1]
            and inner[0] + inner[2] <= outer[0] + outer[2]
            and inner[1] + inner[3] <= outer[1] + outer[3])


def band_rects(entries: dict) -> list[tuple[str, list[float]]]:
    """The bands an overlap check must look at: everything except rows nested in a block.

    A block (row.textureRef) owns its meta/path/action rows by design, so those children are not
    separate bands. A child that LEAKS out of its block is no longer contained by anything, so it
    rejoins this list and gets checked - which is how a block whose height no longer matches its
    content is caught.
    """
    bands = [(key, rect) for key, rect in entries.items() if key.startswith(BAND_PREFIXES)]
    outer = []
    for key, rect in bands:
        if any(other_key != key and contains(other, rect) for other_key, other in bands):
            continue
        outer.append((key, rect))
    return outer


def overlap_problems(layouts: dict) -> list[str]:
    """No two visible bands may overlap, and no band may be flush against another.

    Why flush counts as a failure: a row that starts on the last pixel of the row above shares
    that pixel with it, which reads as two boxes glued together (this is exactly how the Params
    strip and the Metallic field collided). A child band nested inside a block (the asset slot's
    meta/path/actions inside row.textureRef) is allowed: that is composition, not collision.
    """
    problems: list[str] = []
    for state, entries in layouts.items():
        bands = band_rects(entries)
        for index, (key_a, a) in enumerate(bands):
            for key_b, b in bands[index + 1:]:
                horizontal = (a[0] < b[0] + b[2] and b[0] < a[0] + a[2])
                if not horizontal:
                    continue
                gap = max(a[1], b[1]) - min(a[1] + a[3], b[1] + b[3])
                if gap < BAND_EPSILON:
                    kind = "overlaps" if gap < 0 else "is flush against"
                    problems.append("%s: %s at %s %s %s at %s (gap %.1fpt)"
                                    % (state, key_a, a, kind, key_b, b, gap))
    return problems


def main() -> int:
    parser = argparse.ArgumentParser(description="Generate Inspector design sheets from tokens.json.")
    parser.add_argument("--check", action="store_true", help="verify the checked-in sheets are current")
    parser.add_argument("--no-png", action="store_true", help="skip PNG export (SVG only)")
    args = parser.parse_args()

    tokens = T.load(DESIGN / "tokens.json")
    expected = {}
    for state in STATES:
        expected["inspector-%s.svg" % state] = Sheet(tokens, state, 1).build()
    expected["inspector-default@2x.svg"] = Sheet(tokens, "default", 2).build()

    layouts = {state: Sheet(tokens, state, 1).layout_after_build() for state in STATES}
    collisions = overlap_problems(layouts)
    if collisions:
        print("design sheet layout is invalid:", file=sys.stderr)
        for problem in collisions:
            print("  - " + problem, file=sys.stderr)
        return 1

    if args.check:
        stale = []
        for name, body in expected.items():
            path = MOCK / name
            if not path.exists():
                stale.append(name + " (missing)")
            elif path.read_text(encoding="utf-8") != body:
                stale.append(name + " (differs)")
        if stale:
            print("Design sheets are stale; regenerate with Design/gen_editor_mock.py:", file=sys.stderr)
            for name in stale:
                print("  - " + name, file=sys.stderr)
            return 1
        print("Design sheets are current (%d files)" % len(expected))
        return 0

    MOCK.mkdir(parents=True, exist_ok=True)
    for name, body in expected.items():
        (MOCK / name).write_text(body, encoding="utf-8")
        print("wrote Design/mock/" + name)

    # Element geometry in pt, per state. The review sheet annotates with it and the pixel
    # assertions (Engine/Test) compare against it; both would otherwise re-derive rectangles
    # from drawing code, which is how an annotation ends up pointing at the wrong row.
    layout_path = MOCK / "layout.json"
    layout_text = json.dumps({"unit": "pt", "panel": [W, H], "states": layouts},
                             indent=2, sort_keys=True) + chr(10)
    if args.check:
        if not layout_path.exists() or layout_path.read_text(encoding="utf-8") != layout_text:
            print("Design/mock/layout.json is stale; regenerate", file=sys.stderr)
            return 1
    else:
        layout_path.write_text(layout_text, encoding="utf-8")
        print("wrote Design/mock/layout.json")

    if args.no_png:
        return 0

    import tempfile

    with tempfile.TemporaryDirectory() as tmp_name:
        tmp = Path(tmp_name)
        targets = [("inspector-" + state + ".svg", 1) for state in STATES]
        targets.append(("inspector-default@2x.svg", 2))
        for name, scale in targets:
            if rasterize(MOCK / name, int(W * scale), int(H * scale), tmp):
                print("wrote Design/mock/" + name.replace(".svg", ".png"))
    return 0


if __name__ == "__main__":
    sys.exit(main())
