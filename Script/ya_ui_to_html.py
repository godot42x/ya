#!/usr/bin/env python3
"""Project a ya-ui-render manifest into a self-contained HTML page.

The engine decided every rectangle; this script decides nothing about layout. It
emits one absolutely positioned div per node, carrying the node identity, so a
person can open the page and press F12 (or hover) and say exactly which node is
wrong. No flex, no grid, no auto sizing: adding any of those would be a second
layout engine.
"""

from __future__ import annotations

import json
import sys
from pathlib import Path

LAYERS = ("Content", "Popup", "Tooltip", "DragIme")
KIND_COLOR = {
    "engine.panel": "#2b2f3a",
    "engine.border": "#3a4a63",
    "engine.text": "transparent",
    "engine.button": "#2f4a3a",
    "engine.image": "#3a2b2b",
}


def esc(value: str) -> str:
    return (value.replace("&", "&amp;").replace("<", "&lt;").replace(">", "&gt;")
                 .replace('"', "&quot;"))


def walk(node: dict, path: str, out: list[str], origin: tuple[float, float] = (0.0, 0.0),
         depth: int = 0) -> None:
    """Nest for hierarchy, but position every child relative to its parent.

    The rects in the manifest are absolute (layer coordinates). A child div is
    laid out inside its parent's box, so the emitted left/top must be the
    difference; data-rect keeps the absolute numbers, which are the numbers
    layout.json and any CI diff compare.
    """
    rect = node.get("rect", {})
    x, y = rect.get("x", 0.0), rect.get("y", 0.0)
    w, h = rect.get("w", 0.0), rect.get("h", 0.0)
    left, top = x - origin[0], y - origin[1]
    name = node.get("name") or "(unnamed)"
    type_id = node.get("typeId") or "?"
    visibility = node.get("visibility", 0)
    # A layer root (depth 0) is the tree's own canvas, not authored content: it must
    # stay transparent, otherwise the last layer covers every earlier one.
    color = "transparent" if depth == 0 else KIND_COLOR.get(type_id, "#33363d")
    opacity = "" if visibility == 0 else " opacity:.45"
    pointer = "pointer-events:none;" if depth == 0 else ""

    out.append(
        f'<div class="n" data-path="{esc(path)}" data-name="{esc(name)}" '
        f'data-type="{esc(type_id)}" data-rect="{x:.2f},{y:.2f},{w:.2f},{h:.2f}" '
        f'style="left:{left:.2f}px;top:{top:.2f}px;width:{w:.2f}px;height:{h:.2f}px;'
        f'{pointer}background:{color};{opacity}">'
    )
    if depth > 0:
        out.append(f'<span class="tag">{esc(name)}</span>')
    for index, child in enumerate(node.get("children") or []):
        child_name = (child.get("name") or f"#{index}").replace("/", "_")
        walk(child, f"{path}/{child_name}", out, (x, y), depth + 1)
    out.append("</div>")


def main() -> int:
    if len(sys.argv) < 3:
        print("usage: ya_ui_to_html.py <layout.json> <out.html>", file=sys.stderr)
        return 2
    manifest = json.loads(Path(sys.argv[1]).read_text(encoding="utf-8"))
    extent = manifest.get("logicalExtent") or {}
    width, height = extent.get("width", 1920), extent.get("height", 1080)

    body: list[str] = []
    for layer in LAYERS:
        node = (manifest.get("layers") or {}).get(layer)
        if node:
            walk(node, layer, body)

    html = TEMPLATE.format(
        width=width, height=height,
        source=esc(str(manifest.get("source", ""))),
        nodes="\n".join(body),
    )
    Path(sys.argv[2]).write_text(html, encoding="utf-8")
    print(f"wrote {sys.argv[2]}  ({len(body)} nodes)")
    return 0


TEMPLATE = """<!DOCTYPE html>
<html lang="zh-CN"><head><meta charset="utf-8">
<title>YA UI projection -- {source}</title>
<style>
  html,body {{ margin:0; padding-right:352px; background:#14161a; color:#cfd3da;
               font:12px/1.4 -apple-system, "Helvetica Neue", sans-serif; }}
  #stage {{ position:relative; width:{width}px; height:{height}px; margin:24px auto;
            background:#1b1e24; outline:1px solid #2c313a; }}
  .n {{ position:absolute; box-sizing:border-box; border:1px dashed rgba(140,170,220,.35); }}
  .n:hover {{ border-color:#ffb454; outline:1px solid #ffb454; outline-offset:-1px;
              background:rgba(255,180,84,.10) !important; }}
  .n.picked {{ border-color:#5ad17a; outline:2px solid #5ad17a; outline-offset:-2px; }}
  .tag {{ position:absolute; top:0; left:0; padding:1px 5px; font-size:10px; color:#9fb3d1;
          background:rgba(0,0,0,.55); white-space:nowrap; pointer-events:none; }}
  #panel {{ position:fixed; right:16px; top:16px; width:320px; padding:12px;
            background:#1b1e24; border:1px solid #2c313a; border-radius:6px; }}
  #panel h1 {{ font-size:12px; margin:0 0 8px; color:#8ea6c8; font-weight:600; }}
  #panel code {{ display:block; word-break:break-all; color:#ffd18a; }}
  #hint {{ color:#6f7a8a; margin-top:8px; }}
</style></head>
<body>
<div id="stage">
{nodes}
</div>
<div id="panel">
  <h1>点击任意节点（或 F12 检查）</h1>
  <code id="path">--</code>
  <div id="hint">path 可直接 grep .yaui / 贴给 agent；data-rect 是引擎算出的矩形。</div>
</div>
<script>
  let picked = null;
  document.getElementById('stage').addEventListener('click', (event) => {{
    const node = event.target.closest('.n');
    if (!node) return;
    event.preventDefault(); event.stopPropagation();
    if (picked) picked.classList.remove('picked');
    picked = node; node.classList.add('picked');
    const path = node.dataset.path + '  [' + node.dataset.type + ']  rect=' + node.dataset.rect;
    document.getElementById('path').textContent = path;
    navigator.clipboard?.writeText(node.dataset.path);
  }}, true);
</script>
</body></html>
"""

if __name__ == "__main__":
    raise SystemExit(main())
