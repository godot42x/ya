#!/usr/bin/env python3
"""Chrome-driving primitives for editor UI acceptance runs.

Acceptance scripts kept mis-reading two things, and both are geometry, not the
control under test:

  * a widget keeps its layout rect after it scrolls out of the viewport, so a
    crop of that rect is a black rectangle -- which reads exactly like "the
    control does nothing";
  * the window size and the DPR belong to the saved layout, so a hardcoded
    width silently scales every crop on a run whose window came up different.

This module answers both from the live tree:

  where(widget)      layout rect + whether the screen still shows it, decided by
                     hit-probing the rect corners and centre through
                     editor.ui.drive (a point nothing takes means clipped);
  crop(widget)       capture, then crop -- refuses when where() says clipped, so
                     a black crop can never be mistaken for a broken control;
  scroll(viewport)   wheel a named scroll viewport at its own centre;
  resize_split(x,dx) drag a dock split boundary, so a panel can be made large
                     enough to work in instead of inheriting the last layout.

All input goes through editor.ui.drive: in-engine synthetic events, no OS
pointer, no foreground change.
"""

from __future__ import annotations

import json
import time
from pathlib import Path

try:  # the repo venv ships ya_tools; a system interpreter running the probe does not
    import ya_tools.launch as launch
except ModuleNotFoundError:  # pragma: no cover - only on a bare interpreter
    launch = None

REPO_ROOT = Path(__file__).resolve().parents[2]
DEFAULT_PROJECT = "HelloMaterial"
PROJECT_FILE = REPO_ROOT / "Example" / DEFAULT_PROJECT / (DEFAULT_PROJECT + ".yaproject")

# The scroll unit the editor's list viewports use, in logical points. Measured on
# DebugImagesScroll: one wheel unit moves the content 40 points.
SCROLL_PX_PER_UNIT = 40.0


class UiError(RuntimeError):
    pass


class EditorUi:
    def __init__(self, project: str = DEFAULT_PROJECT, capture_path: Path | None = None,
                 transport=None):
        """transport(argv) -> stdout text. argv is what follows ./ya control call
        --project X, so a caller holding an editor session can route it directly;
        the default spawns the CLI."""
        self._transport = transport
        self.project = project
        self.capture_path = Path(capture_path or "/tmp/ya_ui_control.png")
        self.dpr = 2.0
        self.window_logical = (0.0, 0.0)
        self._seq = 0

    # plumbing
    def call(self, *args: str) -> str:
        if launch is None:
            raise UiError("needs the repo interpreter (ya_tools) or an explicit transport")
        proc = launch.run(["./ya", "control", "call", "--project", self.project, *args],
                          cwd=str(REPO_ROOT), capture_output=True, text=True)
        return proc.stdout

    def method(self, name: str, params: dict) -> dict:
        out = self._invoke(["--method", name, json.dumps(params)])
        try:
            return json.loads(out)
        except json.JSONDecodeError:
            return {"raw": out}

    # queries
    def _invoke(self, argv: list[str]) -> str:
        if self._transport is not None:
            return self._transport(argv)
        return self.call(*argv)

    def cmd(self, name: str, args: dict) -> dict:
        try:
            return json.loads(self._invoke([name, json.dumps(args)]))
        except json.JSONDecodeError:
            return {}

    def find(self, wid: str = "", text: str = "", limit: int = 16) -> list[dict]:
        query = {"limit": limit}
        if wid:
            query["id"] = wid
        if text:
            query["text"] = text
        if len(query) == 1:
            raise UiError("find needs an id or a text")
        return self.cmd("editor.ui.find", query).get("widgets", []) or []

    def one(self, wid: str) -> dict | None:
        hits = self.find(wid=wid, limit=1)
        return hits[0] if hits else None

    def drive(self, steps: list[dict]) -> dict:
        return self.cmd("editor.ui.drive", {"steps": steps})

    # geometry
    def refresh_geometry(self) -> tuple[float, tuple[float, float]]:
        """DPR and window size from the live tree.

        The floating dock host spans the window, so its rect is the logical
        window size; the capture is in device pixels. Neither number is a
        constant across runs.
        """
        self.capture()
        from PIL import Image
        shot_w = Image.open(self.capture_path).size[0]
        host = self.one("EditorDockFloatingHost")
        if host:
            w, h = host["rect"]["w"], host["rect"]["h"]
            if w > 0:
                raw = shot_w / w
                self.dpr = min((1.0, 2.0, 3.0), key=lambda cand: abs(raw - cand))
                self.window_logical = (w, h)
                return self.dpr, self.window_logical
        # Fall back to the capture size alone: still better than a fixed guess.
        self.window_logical = (shot_w / self.dpr, Image.open(self.capture_path).size[1] / self.dpr)
        return self.dpr, self.window_logical

    def hit(self, x: float, y: float) -> dict:
        res = self.drive([{"kind": "move", "x": float(x), "y": float(y)}])
        steps = res.get("steps") or [{}]
        return {"widget": steps[0].get("widget", ""), "route": steps[0].get("route", "not_handled")}

    def where(self, wid: str) -> dict | None:
        """Rect plus whether the screen still shows the widget.

        Hit-probing the corners and centre is the honest test: layout does not
        clip, paint does, and a point outside every visible region is taken by
        nothing (route not_handled).
        """
        w = self.one(wid)
        if not w:
            return None
        r = dict(w["rect"])
        win_w, win_h = self.window_logical
        inside_window = (r["x"] >= 0 and r["y"] >= 0 and
                         r["x"] + r["w"] <= win_w + 0.5 and r["y"] + r["h"] <= win_h + 0.5)
        inset = 2.0
        points = [(r["x"] + inset, r["y"] + inset),
                  (r["x"] + r["w"] - inset, r["y"] + inset),
                  (r["x"] + inset, r["y"] + r["h"] - inset),
                  (r["x"] + r["w"] - inset, r["y"] + r["h"] - inset),
                  (r["x"] + r["w"] / 2.0, r["y"] + r["h"] / 2.0)]
        hits = [self.hit(px, py) for px, py in points]
        reachable = sum(1 for h in hits if h["route"] != "not_handled")
        return {"id": wid, "rect": r, "inside_window": inside_window,
                "reachable_points": reachable, "points": len(points),
                "fully_visible": inside_window and reachable == len(points),
                "hits": hits}

    def viewport(self, viewport_id: str) -> dict:
        v = self.one(viewport_id)
        if not v:
            raise UiError("no viewport named %s" % viewport_id)
        return v["rect"]

    def scroll(self, viewport_id: str, units: float) -> dict:
        """Wheel at the viewport's own centre (the event needs a position first)."""
        v = self.viewport(viewport_id)
        cx, cy = v["x"] + v["w"] / 2.0, v["y"] + v["h"] / 2.0
        return self.drive([{"kind": "move", "x": cx, "y": cy},
                           {"kind": "wheel", "x": cx, "y": cy, "dy": float(units)}])

    def ensure_visible(self, wid: str, viewport_id: str, margin: float = 2.0,
                       tries: int = 40) -> dict:
        """Scroll the widget into its viewport, then prove the screen shows it."""
        for _ in range(tries):
            info = self.where(wid)
            if info is None:
                raise UiError("no widget named %s" % wid)
            if info["fully_visible"]:
                return info
            v = self.viewport(viewport_id)
            top, bottom = v["y"] + margin, v["y"] + v["h"] - margin
            r = info["rect"]
            if r["y"] + r["h"] > bottom:
                units = -max(1, int((r["y"] + r["h"] - bottom) / SCROLL_PX_PER_UNIT + 0.999))
            else:
                units = max(1, int((top - r["y"]) / SCROLL_PX_PER_UNIT + 0.999))
            self.scroll(viewport_id, units)
            time.sleep(0.05)
        return self.where(wid)

    def resize_split(self, split_x: float, split_y: float, dx: float, slices: int = 14) -> dict:
        """Drag a dock split boundary by dx.

        The boundary is the few-point gap between two dock stacks; it is not a
        named widget, so the caller passes its coordinates (see split_x_of).
        """
        res = self.drive([{"kind": "drag", "x": float(split_x), "y": float(split_y),
                           "dx": float(dx), "slices": slices}])
        steps = res.get("steps") or [{}]
        return {"route": steps[0].get("route", "not_handled"), "raw": res}

    def split_x_of(self, stack_id: str, gap: float = 3.0) -> float:
        s = self.one(stack_id)
        if not s:
            raise UiError("no dock stack named %s" % stack_id)
        return s["rect"]["x"] - gap

    # pixels
    def capture(self, warmup_frames: int = 5) -> str:
        self._seq += 1
        self.capture_path = Path(self.capture_path)
        res = self.method("capture_screenshot", {"path": str(self.capture_path),
                                                 "target": "presentation",
                                                 "warmup_frames": warmup_frames})
        if "raw" in res or not self.capture_path.exists():
            raise UiError("capture_screenshot failed: %s" % res)
        return str(self.capture_path)

    def capture_settled(self, rounds: int = 12) -> str:
        """Capture until two consecutive frames are identical.

        An evidence screenshot that nobody can read is worse than none: the first
        attempt after a resize or a tab switch comes back torn, and "torn" looks
        like a rendering defect in whatever the shot was meant to prove.
        """
        previous = None
        for _ in range(rounds):
            self.capture()
            digest = Path(self.capture_path).read_bytes()
            if previous is not None and digest == previous:
                return str(self.capture_path)
            previous = digest
            time.sleep(0.12)
        return str(self.capture_path)

    def crop(self, wid: str, require_visible: bool = True):
        """PIL image of the widget, or UiError when the screen does not show it.

        Cropping first and discovering the black afterwards is the failure this
        guards: the black crop looks like a dead control.
        """
        info = self.where(wid)
        if info is None:
            raise UiError("no widget named %s" % wid)
        if require_visible and not info["fully_visible"]:
            raise UiError("%s is not fully on screen (inside_window=%s, reachable %d/%d points); "
                          "scroll it in or enlarge its dock first"
                          % (wid, info["inside_window"], info["reachable_points"], info["points"]))
        self.capture()
        from PIL import Image
        im = Image.open(self.capture_path).convert("RGB")
        r = info["rect"]
        box = (int(round(r["x"] * self.dpr)), int(round(r["y"] * self.dpr)),
               int(round((r["x"] + r["w"]) * self.dpr)), int(round((r["y"] + r["h"]) * self.dpr)))
        return im.crop(box)


def main() -> int:
    """Self-check on the live editor: window size, clipped detection, scroll, split resize.

    Runs in the repo interpreter (ya_tools.launch). Pixel work needs Pillow, so
    crop()/refresh_geometry() are exercised by the acceptance probe instead.
    """
    ui = EditorUi()
    host = ui.one("EditorDockFloatingHost")
    print("window logical:", host["rect"] if host else "missing")
    ui.drive([{"kind": "click", "id": "Tab_Debug"}])
    time.sleep(0.6)
    print("viewport:", ui.viewport("DebugImagesScroll"))
    below = ui.one("DebugSlotPreview_0")
    print("slot0 before scroll: clipped=%s visibleRect=%s"
          % (below["clipped"], below["visibleRect"]))
    v = ui.viewport("DebugImagesScroll")
    for _ in range(20):
        w = ui.one("DebugSlotPreview_0")
        if not w["clipped"]:
            break
        ui.scroll("DebugImagesScroll", -1)
    w = ui.one("DebugSlotPreview_0")
    print("slot0 after scroll: clipped=%s y=%.0f" % (w["clipped"], w["rect"]["y"]))
    before = ui.one("DebugImagesScroll")["rect"]["w"]
    ui.resize_split(ui.split_x_of("DockStack3"), 400.0, -200.0)
    time.sleep(0.2)
    after = ui.one("DebugImagesScroll")["rect"]["w"]
    print("panel width: %.0f -> %.0f" % (before, after))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
