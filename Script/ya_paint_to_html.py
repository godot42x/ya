#!/usr/bin/env python3
"""Project engine draw items (paint.json) to a filled HTML page.

The layout projector (ya_ui_to_html.py) answers "which node is where": it draws
rectangles and names, so a correct UI looks like boxes. This one answers "what is
painted there": fills, text and sprite slices, in the order the engine emits them.

Fidelity: T2. Colours and rectangles are exact; glyphs come from the browser, so
text will never be pixel-identical, and sprite slices are drawn as flat colour
unless the atlas is supplied.
"""

from __future__ import annotations

import html
import json
import sys
from pathlib import Path


def rgba(color: dict) -> str:
    r, g, b, a = (color.get(k, 0.0) for k in ("r", "g", "b", "a"))
    return "rgba(" + ",".join(str(round(c * 255)) for c in (r, g, b)) + "," + str(round(a, 3)) + ")"


def main() -> int:
    if len(sys.argv) < 3:
        print("usage: ya_paint_to_html.py <paint.json> <out.html>")
        return 2
    snapshot = json.loads(Path(sys.argv[1]).read_text(encoding="utf-8"))
    items = snapshot.get("items", [])
    width = int(round(float(snapshot.get("extent", {}).get("width", 1280))))
    height = int(round(float(snapshot.get("extent", {}).get("height", 720))))

    parts: list[str] = []
    for index, item in enumerate(items):
        pos, size = item.get("pos", {}), item.get("size", {})
        x, y = float(pos.get("x", 0.0)), float(pos.get("y", 0.0))
        w, h = float(size.get("x", 0.0)), float(size.get("y", 0.0))
        style = [
            "position:absolute",
            "left:" + str(round(x, 2)) + "px",
            "top:" + str(round(y, 2)) + "px",
            "width:" + str(round(w, 2)) + "px",
            "height:" + str(round(h, 2)) + "px",
        ]
        clip = item.get("clip")
        if clip and item.get("clipped"):
            cpos, csize = clip.get("pos", {}), clip.get("size", {})
            cx, cy = float(cpos.get("x", 0.0)), float(cpos.get("y", 0.0))
            cw, ch = float(csize.get("x", width)), float(csize.get("y", height))
            top = max(0.0, cy - y)
            left = max(0.0, cx - x)
            bottom = max(0.0, (y + h) - (cy + ch))
            right = max(0.0, (x + w) - (cx + cw))
            style.append("clip-path:inset(" + " ".join(round(v, 2).__str__() + "px" for v in (top, right, bottom, left)) + ")")
        kind = item.get("kind")
        if kind == "text":
            text = html.escape(item.get("text", ""))
            style += ["color:" + rgba(item.get("color", {})), "font:400 " + str(round(max(8.0, h * 0.92), 1)) + "px/1 Georgia, serif",
                      "white-space:pre", "overflow:hidden"]
            parts.append('<div style="' + ";".join(style) + '">' + text + "</div>")
        else:
            style.append("background:" + rgba(item.get("color", {})))
            if kind == "sprite":
                style.append("opacity:0.92")
            parts.append('<div data-kind="' + str(kind) + '" style="' + ";".join(style) + '"></div>')

    page = (
        "<!DOCTYPE html><html><head><meta charset=\"utf-8\"><title>paint</title></head>"
        '<body style="margin:0;background:#0d0f0e">'
        '<div style="position:relative;width:' + str(width) + "px;height:" + str(height) + 'px;overflow:hidden">'
        + "".join(parts) + "</div></body></html>"
    )
    Path(sys.argv[2]).write_text(page, encoding="utf-8")
    print("wrote " + sys.argv[2] + "  (" + str(len(items)) + " items)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
