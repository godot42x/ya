#!/usr/bin/env python3
"""IR -> .yaui. The engine half of the design toolchain.

The input is pages/dialogue.ir.json: a semantic tree (frame / box / text / image) with
layout intent in the engine's own vocabulary -- direction, spacing, padding, fill,
cross-alignment, line height. The other renderer, Script/ui-design/render-html.ts,
reads the same file. Whatever one can express, the other must too; a node kind this
file does not handle fails the build instead of approximating.

Mapping (keep in step with render-html.ts):

    frame anchor bottom-centre -> UICanvasSlot, pivot (0.5, 1), fixed width
    box direction row/column   -> _boxLayout._direction 0/1
    box spacing                -> _boxLayout._spacing
    box padding [x, y]         -> _boxLayout._padding
    box background             -> engine.border around a padded container
    box size fill              -> UIBoxSlot sizeRule Fill, weight 1
    box cross stretch/start     -> crossAlignment 0/1
    text lineHeight            -> the text slot's height (engine text boxes are intrinsic)
    text align end             -> _hAlign 2
"""

from __future__ import annotations

import json
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
IR = ROOT / "Script/ui-design/pages/dialogue.ir.json"
OUT_DIR = ROOT / "Example/2DRpgPrototype/Content/UI"

SIZE_AUTO, SIZE_FILL = 0, 1
CROSS_STRETCH, CROSS_START = 0, 1
DIR_ROW, DIR_COLUMN = 0, 1
ALIGN_START, ALIGN_CENTER, ALIGN_END = 0, 1, 2


def rgba(css: str, alpha: float = 1.0) -> list[float]:
    """#rrggbb -> the 0..1 float quad the document stores."""
    value = css.lstrip("#")
    return [int(value[i:i + 2], 16) / 255.0 for i in (0, 2, 4)] + [alpha]


def node(type_id, name, fields=None, children=None, slots=None):
    merged = dict(fields or {})
    merged["__base__"] = {"UIElement": {"_name": name}}
    return {
        "version": 2,
        "typeId": type_id,
        "fields": merged,
        "children": children or [],
        # None means "the parent owns this edge's slot": finalise() fills it from the
        # children's declared slots. An empty list would mean a node with children and
        # no slots, which the loader rejects.
        "childSlots": slots,
    }


def box_slot(size="fixed", cross=CROSS_START, width=None, height=None, weight=1.0, margin_right=0.0):
    w = float(width or 0.0)
    h = float(height or 0.0)
    return {
        "type": "box",
        "sizeRule": SIZE_FILL if size == "fill" else SIZE_AUTO,
        "weight": weight,
        "margin": {"left": 0.0, "top": 0.0, "right": margin_right, "bottom": 0.0},
        "crossAlignment": cross,
        "minSize": [w, h], "maxSize": [w if w else 1000000.0, h if h else 1000000.0],
        "preferredSize": [w, h],
        "participatesInLayout": True,
    }


def content_slot():
    return {"type": "content", "hAlign": 0, "vAlign": 0,
            "padding": {"left": 0.0, "top": 0.0, "right": 0.0, "bottom": 0.0}}


def box_layout(direction, spacing, padding):
    return {"_boxLayout": {"_direction": direction, "_spacing": float(spacing),
                           "_padding": [float(padding[0]), float(padding[1])]}}


def emit_text(spec):
    fields = {
        "_text": spec["text"],
        "_fontSize": int(spec["size"]),
        "_color": rgba(spec["color"]),
        "_hAlign": {"start": ALIGN_START, "center": ALIGN_CENTER, "end": ALIGN_END}[spec["align"]],
        "_bWrap": bool(spec["wrap"]),
    }
    height = round(float(spec["size"]) * float(spec["lineHeight"]), 1)
    # Engine text boxes are intrinsic: the line box has to be handed over, or the two
    # renderers disagree by the difference between CSS line-height and font ascent.
    out = node("engine.text", spec["name"], fields, [], None)
    out["_slot"] = box_slot(size="fill" if spec["wrap"] else "fixed",
                            cross=CROSS_STRETCH if spec["align"] == "end" or spec["wrap"] else CROSS_START,
                            height=height)
    return out


def emit_image(spec):
    out = node("engine.image", spec["name"], {}, [], None)
    out["_slot"] = box_slot(width=spec["width"], height=spec["height"])
    return out


def emit_box(spec):
    direction = DIR_ROW if spec["direction"] == "row" else DIR_COLUMN
    spacing, padding = spec["spacing"], spec["padding"]
    flow, overlay = [], []
    horizontal_pad = None

    if spec.get("accentBar"):
        # The accent is decoration at the panel's leading edge, outside the padding. The
        # edge has no overlay slot for decoration, so the box sheds its horizontal padding
        # and the accent hands the same amount back through its own margin: the first real
        # child still starts at padding[0] from the panel edge.
        bar = float(spec["accentBar"])
        accent = node("engine.border", spec["name"] + "Accent",
                      {"_color": rgba(spec["accentColor"]), "_cornerRadius": 2.0})
        accent["_slot"] = box_slot(width=bar, cross=CROSS_STRETCH,
                                   margin_right=float(padding[0]) - bar - float(spacing))
        flow.append(accent)
        horizontal_pad = float(padding[0])
        padding = [0.0, padding[1]]

    overlay_specs = []
    for child in spec["children"]:
        emitted = emit(child)
        if child.get("overlay"):
            overlay.append(emitted)
            overlay_specs.append(child["overlay"])
        else:
            flow.append(emitted)

    if horizontal_pad is not None and flow:
        for child in reversed(flow):
            candidate = child.get("_slot")
            if isinstance(candidate, dict) and candidate.get("type") == "box":
                candidate["margin"]["right"] = horizontal_pad
                break

    container = node("engine.container", spec["name"],
                     box_layout(direction, spacing, padding), flow, None)
    inner = container

    if overlay:
        for child, spec_overlay in zip(overlay, overlay_specs):
            child["_slot"] = {
                "type": "overlay",
                # EUIOverlayAlignment: Fill=0, Start=1, Center=2, End=3.
                "hAlign": {"start": 1, "center": 2, "end": 3, "fill": 0}.get(spec_overlay["hAlign"], 0),
                "vAlign": {"start": 1, "center": 2, "end": 3, "fill": 0}.get(spec_overlay["vAlign"], 0),
                "padding": {"left": float(spec_overlay["padding"][0]), "top": 0.0,
                            "right": float(spec_overlay["padding"][0]),
                            "bottom": float(spec_overlay["padding"][1])},
                "preferredSize": [0.0, 0.0],
            }
        container["_slot"] = {
            "type": "overlay", "hAlign": 0, "vAlign": 0,
            "padding": {"left": 0.0, "top": 0.0, "right": 0.0, "bottom": 0.0},
            "preferredSize": [0.0, 0.0],
        }
        inner = node("engine.overlay", spec["name"] + "Stack", {}, [container] + overlay, None)

    if spec.get("background"):
        # Paint the box, then lay out inside it: CSS draws the background under the
        # padding, so the border must be the outer node and the padding its content.
        inner = node("engine.border", spec["name"] + "Fill",
                     {"_color": rgba(spec["background"]),
                      "_cornerRadius": float(spec.get("radius") or 0.0)},
                     [inner], [content_slot()])

    stroke = float(spec.get("stroke") or 0.0)
    width = spec.get("width")
    height = spec.get("height")
    if width is not None:
        width = float(width) - 2.0 * stroke
    if height is not None:
        height = float(height) - 2.0 * stroke
    inner["_slot"] = box_slot(size=spec["size"],
                              cross=CROSS_STRETCH if spec["cross"] == "stretch" else CROSS_START,
                              width=width, height=height)
    return inner


def emit(node_spec):
    kind = node_spec["kind"]
    if kind == "text":
        return emit_text(node_spec)
    if kind == "image":
        return emit_image(node_spec)
    if kind == "box":
        return emit_box(node_spec)
    raise SystemExit(f"no engine mapping for IR node kind '{kind}' ({node_spec.get('name')})")


def finalise(tree):
    """Give every child the slot it declared, then hand the parent its own slot up.

    A node never carries its own childSlots: the slot belongs to the edge, and the
    parent is the only place that knows the order. Passing a slot down into a child
    made the document invalid (childSlots without children).
    """
    slot = tree.pop("_slot", None)
    children = [finalise(child) for child in tree["children"]]
    tree["children"] = children
    if tree["childSlots"] is None:
        tree["childSlots"] = [
            child.pop("_slot", None) or (content_slot() if index == 0 else box_slot())
            for index, child in enumerate(children)
        ]
    else:
        for child in children:
            child.pop("_slot", None)
    if slot is not None:
        tree["_slot"] = slot
    return tree


def build_document(entry):
    root_ir = entry["ir"]
    if root_ir["kind"] != "frame":
        raise SystemExit("the screen root must be a frame")

    panel = emit(root_ir["children"][0])
    root = node("engine.panel", root_ir["name"], {}, [panel], [{
        "type": "canvas",
        "anchorMin": [0.5, 1.0], "anchorMax": [0.5, 1.0],
        "offset": [0.0, -float(root_ir["marginBottom"])],
        "minSize": [0.0, 0.0], "maxSize": [1000000.0, 1000000.0],
        "offsets": {"left": 0.0, "top": 0.0, "right": 0.0, "bottom": 0.0},
        "alignmentH": ALIGN_START, "alignmentV": 0,
        "widthSizeMode": 1, "heightSizeMode": 1,
        "pivot": [0.5, 1.0],
        "preferredSize": [float(root_ir["width"]), 0.0],
        "fixedSize": [float(root_ir["width"]), 0.0],
    }])
    return finalise(root)


def main() -> int:
    entries = json.loads(IR.read_text())
    written = []
    for entry in entries:
        document = build_document(entry)
        path = OUT_DIR / f"Dialogue.{entry['state']}.generated.yaui.json"
        path.write_text(json.dumps(document, indent=2, ensure_ascii=False) + "\n")
        written.append(path.name)
    print("wrote " + ", ".join(written))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
