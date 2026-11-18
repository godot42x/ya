#!/usr/bin/env python3
"""The design board: one canvas, every screen, every state.

Why HTML instead of one SVG per screen:
  * a board needs zoom/pan and many frames in one place; a single SVG makes every
    frame a coordinate problem again;
  * HTML is laid out by the browser, so a screen is ~20 lines of semantic markup
    instead of hundreds of x/y/w/h numbers -- far fewer tokens to write, and a
    restyle is one CSS change;
  * states differ by one class, so a state matrix is a loop, not a second drawing.

The board is a DESIGN artifact: it never ships and is not a layout source. Real
geometry stays in the engine (.yaui + WidgetTree). The browser owning layout is the
point here -- it is the fastest way to see intent.
"""

from __future__ import annotations

import html
import json
from pathlib import Path

HERE = Path(__file__).resolve().parent
TOKENS = json.loads((HERE / "tokens.json").read_text(encoding="utf-8"))
SCHEME = TOKENS.get("defaultScheme", "daylight")
P = TOKENS["schemes"][SCHEME]
T = TOKENS["type"]
S = TOKENS["shape"]
L = TOKENS["layout"]
W, H = 1280, 720


def screen_dialogue(speaker, lines, choices, selected, hint):
    body = "".join("<p>" + html.escape(line) + "</p>" for line in lines)
    rows = ""
    if choices:
        items = []
        for index, choice in enumerate(choices, start=1):
            mark = ' class="sel"' if index == selected else ""
            items.append("<li" + mark + "><b>" + str(index) + ".</b><span>" +
                         html.escape(choice) + "</span></li>")
        rows = '<ul class="choices">' + "".join(items) + "</ul>"
    return (
        '<div class="screen"><div class="panel">'
        '<div class="accent"></div>'
        '<div class="portrait"><i></i><b></b><small>portrait</small></div>'
        '<div class="text">'
        '<div class="speaker">' + html.escape(speaker) + "</div>"
        '<div class="body">' + body + "</div>" + rows +
        "</div>"
        '<div class="hint">' + html.escape(hint) + "</div>"
        "</div></div>"
    )


def screen_stub(title, note):
    return ('<div class="screen stub"><div class="stub-title">' + html.escape(title) +
            '</div><div class="stub-note">' + html.escape(note) + "</div></div>")


STATES = {
    "default": dict(speaker="Warden",
                    lines=["The eastern gate will not hold past dusk.",
                           "Say what you will, and say it quickly."],
                    choices=[], selected=0, hint="Space · continue"),
    "choices": dict(speaker="Warden",
                    lines=["The eastern gate will not hold past dusk."],
                    choices=["Send the militia. The town can spare them.",
                             "Seal the gate and fall back to the keep.",
                             "Ask what he is not telling me."],
                    selected=2, hint="up/down · Enter · choose"),
    "narration": dict(speaker="Narrator",
                      lines=["Rain had been falling since the first bell.",
                             "By nightfall the road to the keep was gone."],
                      choices=[], selected=0, hint="Space · continue"),
}

SCREENS = [
    ("dialogue", "Dialogue", "对话：名牌 / 正文 / 选项 / 提示"),
    ("battle-hud", "Battle HUD", "战斗：行动点 + 技能条 + 头顶血条（待设计）"),
    ("inventory", "Inventory", "背包：网格 + 详情（待设计）"),
    ("title", "Title", "标题：菜单 + 版本信息（待设计）"),
]


def frame(label, body, width):
    slot_w = int(W * width)
    slot_h = int(H * width)
    return ('<figure class="slot" style="width:' + str(slot_w) + "px;height:" +
            str(slot_h + 28) + 'px"><div class="scaled" style="transform:scale(' +
            str(width) + ')">' + body + "</div><figcaption>" + html.escape(label) +
            "</figcaption></figure>")


def main():
    out = HERE / "board"
    out.mkdir(exist_ok=True)

    overview = "".join(
        frame(title, screen_dialogue(**STATES["default"]) if key == "dialogue" else screen_stub(title, note), 0.28)
        for key, title, note in SCREENS
    )
    states = "".join(frame("state: " + name, screen_dialogue(**spec), 0.52) for name, spec in STATES.items())
    detail = frame("dialogue · 1:1", screen_dialogue(**STATES["choices"]), 1.0)

    css_vars = "\n".join("  --" + k + ": " + str(v) + ";" for k, v in P.items())
    css_vars += "\n  --type-title:" + str(T["title"]) + "px; --type-speaker:" + str(T["speaker"]) +                 "px; --type-body:" + str(T["body"]) + "px; --type-choice:" + str(T["choice"]) +                 "px; --type-caption:" + str(T["caption"]) + "px;"
    css_vars += ("\n  --radius:" + str(S["radius"]) + "px; --stroke:" + str(S["stroke"]) +
                 "px; --accent-bar:" + str(S["accentBar"]) + "px; --portrait:" + str(S["portrait"]) + "px;")
    css_vars += ("\n  --pad:" + str(L["panelPadding"]) + "px; --gap:" + str(L["gap"]) +
                 "px; --row:" + str(L["choiceRowHeight"]) + "px; --plate:" + str(L["speakerPlateWidth"]) + "px;")

    (out / "index.html").write_text(
        TEMPLATE.format(vars=css_vars, scheme=SCHEME, w=W, h=H,
                        overview=overview, detail=detail, states=states), encoding="utf-8")
    print("wrote", out / "index.html")
    return 0


TEMPLATE = """<!DOCTYPE html>
<html lang="zh-CN"><head><meta charset="utf-8">
<title>2DRpgPrototype design board ({scheme})</title>
<style>
:root {{
{vars}
}}
* {{ box-sizing:border-box; }}
body {{ margin:0; background:#d8d0c0; color:var(--text);
        font-family:"Helvetica Neue", "PingFang SC", system-ui, sans-serif; }}
#viewport {{ position:fixed; inset:0; overflow:hidden; cursor:grab; }}
#viewport.dragging {{ cursor:grabbing; }}
#board {{ position:absolute; transform-origin:0 0; }}
h1 {{ font-size:15px; letter-spacing:.5px; color:#5a5040; margin:0 0 10px 2px; font-weight:600; }}
section {{ margin:0 0 34px; }}
section > h2 {{ font-size:12px; color:#6c614c; margin:0 0 8px 2px; font-weight:600;
                text-transform:uppercase; letter-spacing:1.2px; }}
.row {{ display:flex; gap:18px; align-items:flex-start; }}
.slot {{ margin:0; position:relative; }}
.slot .scaled {{ position:absolute; top:0; left:0; transform-origin:top left; }}
figcaption {{ position:absolute; bottom:0; left:0; font-size:11px; color:#6c614c; }}

.screen {{ width:{w}px; height:{h}px; position:relative; overflow:hidden;
          background:linear-gradient(180deg, #f6efe1, #e6dcc8); }}
.screen::before {{ content:""; position:absolute; inset:0;
  background-image:linear-gradient(rgba(120,100,70,.10) 1px, transparent 1px),
                   linear-gradient(90deg, rgba(120,100,70,.10) 1px, transparent 1px);
  background-size:64px 64px; }}
.panel {{ position:absolute; left:64px; right:64px; bottom:48px;
  display:grid; grid-template-columns:var(--portrait) 1fr;
  gap:var(--pad); padding:var(--pad); background:var(--panel);
  border:var(--stroke) solid var(--stroke); border-radius:var(--radius);
  box-shadow:0 10px 26px rgba(60,45,25,.18); }}
.accent {{ position:absolute; left:calc(-1 * var(--stroke)); top:var(--pad); bottom:var(--pad);
  width:var(--accent-bar); background:var(--accent); border-radius:2px; }}
.portrait {{ position:relative; width:var(--portrait); height:var(--portrait); border-radius:4px;
  background:var(--panelAlt); border:1px solid var(--stroke);
  display:flex; flex-direction:column; align-items:center; justify-content:center; gap:2px; }}
.portrait i {{ width:26px; height:26px; border-radius:50%; background:var(--muted); opacity:.45; }}
.portrait b {{ width:44px; height:22px; border-radius:22px 22px 0 0; background:var(--muted); opacity:.35; }}
.portrait small {{ position:absolute; bottom:-17px; font-size:var(--type-caption); color:var(--muted); }}
.text {{ display:flex; flex-direction:column; gap:10px; min-width:0; }}
.speaker {{ align-self:flex-start; padding:4px 14px; font-size:var(--type-speaker);
  color:var(--accent); background:var(--panelAlt); border:1px solid var(--stroke); border-radius:3px; }}
.body p {{ margin:0; font-size:var(--type-body); line-height:1.65; }}
.choices {{ list-style:none; margin:6px 0 0; padding:0; display:flex; flex-direction:column; gap:8px; }}
.choices li {{ display:flex; gap:14px; align-items:center; min-height:var(--row);
  padding:0 14px; border:1px solid transparent; border-radius:4px;
  color:var(--muted); font-size:var(--type-choice); }}
.choices li.sel {{ color:var(--text); background:var(--panelAlt); border-color:var(--accent); }}
.choices li.sel b {{ color:var(--accent); }}
.hint {{ position:absolute; right:var(--pad); bottom:10px; font-size:var(--type-caption); color:var(--muted); }}
.stub {{ display:flex; flex-direction:column; align-items:center; justify-content:center; gap:6px;
  border:2px dashed #c3b193; border-radius:10px; }}
.stub-title {{ font-size:30px; color:#8b7f68; }}
.stub-note {{ font-size:14px; color:#a99d86; }}

#hud {{ position:fixed; right:16px; bottom:16px; display:flex; gap:8px; align-items:center;
  background:#f4efe4; border:1px solid #bfb49e; border-radius:8px; padding:8px 10px;
  font-size:12px; color:#5a5040; }}
#hud button {{ font:inherit; padding:2px 9px; border:1px solid #bfb49e; border-radius:5px;
  background:#fff; cursor:pointer; }}
</style></head>
<body>
<div id="viewport"><div id="board">
  <section><h1>2DRpgPrototype · 设计板</h1>
    <h2>总览 · 全部界面</h2><div class="row">{overview}</div></section>
  <section><h2>状态矩阵 · 同一块在三种内容下</h2><div class="row">{states}</div></section>
  <section><h2>单屏详图 · 1:1</h2><div class="row">{detail}</div></section>
</div></div>
<div id="hud"><button id="out">-</button><span id="zoom">100%</span><button id="in">+</button>
  <button id="fit">fit</button><span>滚轮缩放 · 拖拽平移</span></div>
<script>
let zoom = 0.55, ox = 40, oy = 30, drag = null;
const board = document.getElementById('board');
const view = document.getElementById('viewport');
function apply() {{
  board.style.transform = 'translate(' + ox + 'px, ' + oy + 'px) scale(' + zoom + ')';
  document.getElementById('zoom').textContent = Math.round(zoom * 100) + '%';
}}
function setZoom(next, cx, cy) {{
  const before = zoom;
  zoom = Math.min(2, Math.max(0.15, next));
  if (cx !== undefined) {{
    ox = cx - (cx - ox) * (zoom / before);
    oy = cy - (cy - oy) * (zoom / before);
  }}
  apply();
}}
view.addEventListener('wheel', (e) => {{
  e.preventDefault();
  setZoom(zoom * (e.deltaY < 0 ? 1.1 : 0.9), e.clientX, e.clientY);
}}, {{ passive: false }});
view.addEventListener('pointerdown', (e) => {{
  drag = {{ x: e.clientX, y: e.clientY, ox: ox, oy: oy }};
  view.classList.add('dragging');
}});
window.addEventListener('pointermove', (e) => {{
  if (!drag) return;
  ox = drag.ox + e.clientX - drag.x;
  oy = drag.oy + e.clientY - drag.y;
  apply();
}});
window.addEventListener('pointerup', () => {{ drag = null; view.classList.remove('dragging'); }});
document.getElementById('in').onclick = () => setZoom(zoom * 1.15);
document.getElementById('out').onclick = () => setZoom(zoom / 1.15);
document.getElementById('fit').onclick = () => {{ zoom = 0.55; ox = 40; oy = 30; apply(); }};
apply();
</script>
</body></html>
"""

if __name__ == "__main__":
    raise SystemExit(main())
