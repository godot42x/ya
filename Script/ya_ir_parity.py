#!/usr/bin/env python3
"""Compare the two renderers of one screen: the HTML preview and the engine frame.

They consume the same IR (Script/ui-design/pages/dialogue.ir.json), so their geometry
must agree. This prints a per-node delta relative to the panel origin -- the panel is
the one box both sides place from the same numbers, so using it as the origin removes
"where the panel sits" from the comparison and leaves "does the panel lay out the same".

Usage:
    ya_ir_parity.py Script/ui-design/pages/dialogue.<state>.html <dir>/layout.json

Inputs are produced by:
    cd Script/ui-design && bun run build.tsx            # pages/dialogue.<state>.html
    ya-ui-render <doc> --size WxH -o <dir>              # <dir>/layout.json
The HTML rects come from a headless Chrome probe over a temp copy of the page, so the
pages in the repo stay plain documents with no script in them.
"""

from __future__ import annotations

import json
import subprocess
import sys
from pathlib import Path

CHROME = "/Applications/Google Chrome.app/Contents/MacOS/Google Chrome"

PROBE = (
    "<script>const out={};"
    "document.querySelectorAll('[data-ir]').forEach((el)=>{"
    "const r=el.getBoundingClientRect();"
    "out[el.dataset.ir]={x:Math.round(r.x),y:Math.round(r.y),w:Math.round(r.width),h:Math.round(r.height)};});"
    "document.body.textContent='RECTS '+JSON.stringify(out);</script>"
)

PAIRS = [
    ("Panel", "Panel"),
    ("Portrait", "Portrait"),
    ("Text", "Text"),
    ("SpeakerPill", "SpeakerPill"),
    ("Body", "Body"),
    ("Choices", "Choices"),
    ("ChoiceRow1", "ChoiceRow1"),
    ("ChoiceRow2", "ChoiceRow2"),
    ("Hint", "Hint"),
]


def html_rects(page: Path, workdir: Path) -> dict:
    """Measure the HTML renderer with headless Chrome over a temp copy of the page."""
    workdir.mkdir(parents=True, exist_ok=True)
    page_copy = workdir / "measure.html"
    page_copy.write_text(page.read_text().replace("</body>", PROBE + "</body>"))
    profile = workdir / "profile"
    # launch-ok: a headless Chrome probe whose DOM is the measurement, not a build step
    out = subprocess.run(
        [CHROME, "--headless=new", "--disable-gpu", "--window-size=1280,720",
         "--virtual-time-budget=2000", "--dump-dom", "--user-data-dir=" + str(profile),
         "file://" + str(page_copy)],
        capture_output=True, text=True).stdout
    marker = out.find("RECTS ")
    if marker < 0:
        raise SystemExit("the probe produced no rects; is the page well formed?")
    # raw_decode stops at the end of the JSON value, so trailing markup is harmless.
    value, _ = json.JSONDecoder().raw_decode(out[marker + 6:].lstrip())
    return value


def load_engine(path: str) -> dict:
    layout = json.loads(Path(path).read_text())
    rects = {}

    def walk(node):
        rects[node["name"]] = node["rect"]
        for child in node.get("children", []):
            walk(child)

    for layer in layout["layers"].values():
        walk(layer)
    return rects


def rel(rect, origin):
    return (rect["x"] - origin["x"], rect["y"] - origin["y"], rect["w"], rect["h"])


def main() -> int:
    if len(sys.argv) < 3:
        print(__doc__)
        return 2
    html = html_rects(Path(sys.argv[1]), Path("/tmp/ya_ir_parity"))
    engine = load_engine(sys.argv[2])
    if "Panel" not in html or "Panel" not in engine:
        print("both sides need a Panel to compare against")
        return 2
    ho, eo = html["Panel"], engine["Panel"]
    print(f"{'node':<12}{'html (rel)':<30}{'engine (rel)':<30}maxD")
    worst = 0.0
    for html_name, engine_name in PAIRS:
        if html_name not in html or engine_name not in engine:
            print(f"{html_name:<12}{'missing':<30}{'':<30}-")
            continue
        h = rel(html[html_name], ho)
        e = rel(engine[engine_name], eo)
        delta = max(abs(a - b) for a, b in zip(h, e))
        worst = max(worst, delta)
        print(f"{html_name:<12}{str(tuple(round(v, 1) for v in h)):<30}"
              f"{str(tuple(round(v, 1) for v in e)):<30}{round(delta, 1)}")
    print(f"\npanel: html {round(ho['w'], 1)}x{round(ho['h'], 1)}  engine {round(eo['w'], 1)}x{round(eo['h'], 1)}")
    print(f"worst delta {round(worst, 1)}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
