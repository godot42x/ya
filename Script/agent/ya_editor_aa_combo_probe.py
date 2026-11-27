#!/usr/bin/env python3
"""Anti-aliasing combo acceptance: does the editor combo reach all three modes?

The evidence is the settings readback, not pixels: this scene animates, so two
captures of the same mode differ by more than two different modes do (measured
~230k px noise floor on the viewport). What a mode change does leave observable
is the section's own state: RuntimeRenderSettingsSection enables the FXAA-only
controls exactly when settings.antiAliasing == FXAA.

  1. open the Render tab, open the combo, read the popup rows (exactly Off/FXAA/TAA)
  2. select each row and confirm the click reached the combo
  3. confirm the FXAA-only controls follow the selection (Off: off, FXAA: on, TAA: off)

Runs on the repo interpreter (ya_tools.launch records every call); needs no
pixels, so no Pillow. Exit 0 when all three hold, 1 otherwise.
"""

import os
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

from ya_ui_control import EditorUi  # noqa: E402

EXPECTED = ("Off", "FXAA", "TAA")


def main():
    ui = EditorUi()  # default transport: ./ya control call, recorded by ya_tools.launch
    step = ui.drive([{"kind": "click", "id": "Tab_Render"}])["steps"][0]
    time.sleep(1.2)
    failures = []
    if step["route"] == "not_handled":
        failures.append("Render tab click did not reach the tab")

    def rows():
        return [w for w in ui.find("Menu", limit=64)
                if w["type"] == "menu_item" and w["visible"]]

    def close_popup():
        for _ in range(5):
            if not rows():
                return
            ui.drive([{"kind": "click", "id": "RenderAntiAliasing"}])
            time.sleep(0.35)

    def exact(widget_id):
        return next((w for w in ui.find(widget_id, limit=32) if w["id"] == widget_id), None)

    close_popup()
    ui.drive([{"kind": "click", "id": "RenderAntiAliasing"}])
    time.sleep(0.45)
    offered = tuple(w["text"] for w in rows())
    print("popup rows:", offered)
    if offered != EXPECTED:
        failures.append("popup offered %r, expected %r" % (offered, EXPECTED))

    for mode in EXPECTED:
        close_popup()
        ui.drive([{"kind": "click", "id": "RenderAntiAliasing"}])
        time.sleep(0.45)
        row = next((w for w in rows() if w["text"] == mode), None)
        if row is None:
            failures.append("%s is not in the popup" % mode)
            continue
        if not row["enabled"]:
            failures.append("%s is disabled in the popup" % mode)
        route = ui.drive([{"kind": "click", "id": row["id"]}])["steps"][0]["route"]
        time.sleep(1.0)
        close_popup()
        drag = exact("RenderFXAASubpixel") or {}
        wanted = mode == "FXAA"
        got = bool(drag.get("enabled"))
        print("%-5s route=%s fxaa_controls=%s" % (mode, route, got))
        if route == "not_handled":
            failures.append("%s row click did not reach the combo" % mode)
        if got != wanted:
            failures.append("%s left the FXAA controls enabled=%s" % (mode, got))

    if failures:
        for line in failures:
            print("FAIL:", line)
        return 1
    print("PASS: the combo offers all three modes and each one reaches the render settings")
    return 0


if __name__ == "__main__":
    sys.exit(main())
