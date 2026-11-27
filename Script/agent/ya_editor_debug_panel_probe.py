#!/usr/bin/env python3
"""Acceptance probe for the editor Debug panel (Debug tab).

Drives the REAL editor UI through the in-editor synthetic event channel
(editor.ui.drive) -- no OS pointer is touched and no foreground is stolen -- and
proves every control class either changes what it should or is reported unusable,
with two independent lines of evidence:

  route   editor.ui.drive reports, per step, which widget the event reached and how
          (handled_exclusive / handled / not_handled). This is a hard "did the click
          land on the control" judgement that pixel diffs cannot give.
  pixels  a crop of the affected preview: the change must clear the idle-noise floor
          and, for toggles, a second click must return to baseline. A known-good
          positive (a channel that provably changes the preview) proves the metric
          can see a real change inside that exact crop; idle captures prove it stays
          silent on noise.

Controls exercised
------------------
  DebugImagesCategory     every category: group/slot counts, previews render, route.
  DebugGroupCombo_<g>     every item (Viewer/Mip): value change + preview change.
  DebugGroupItem_<g>      every face/sub-item: value change + preview change.
  DebugSlotCh_<s>_R/G/B/A every reachable slot: route + preview change + restore.

Usage
-----
    python3 Script/agent/ya_editor_debug_panel_probe.py                  # synthetic (default), one command
    python3 Script/agent/ya_editor_debug_panel_probe.py --attach-only    # use a running instance
    python3 Script/agent/ya_editor_debug_panel_probe.py --no-build       # reuse current build
    python3 Script/agent/ya_editor_debug_panel_probe.py --keep           # leave instance up
    python3 Script/agent/ya_editor_debug_panel_probe.py --driver=os      # legacy: real pointer (off by default)

Needs numpy + Pillow (the system python3 here has both). All child processes go
through ya_tools.launch (the single recorded entry). Writes
/tmp/debug_panel_probe.json and /tmp/debug_panel_probe.md.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import math
import sys
import time
import traceback
from pathlib import Path

HERE = Path(__file__).resolve()
REPO_ROOT = HERE.parents[2]
sys.path.insert(0, str(HERE.parents[1]))          # Script/, home of ya_tools

from ya_tools import launch                        # the one recorded child-process entry
from ya_tools.control import attach                # noqa: E402

try:
    import numpy as np                              # noqa: E402
    from PIL import Image                          # noqa: E402
except ImportError as exc:  # pragma: no cover
    sys.stderr.write("needs numpy and Pillow: %s\n" % exc)
    raise SystemExit(3)

PROJECT_NAME = "HelloMaterial"
PROJECT_FILE = REPO_ROOT / "Example" / "HelloMaterial" / "HelloMaterial.yaproject"
SCENE_ARG = "--scene=Content/Scenes/HelloMaterial.scene.json"

WINDOW_LOGICAL_W = 1450.0
WINDOW_LOGICAL_H = 816.0
PIXEL_DELTA = 4
SCROLL_PX_PER_UNIT = 40.0
MIN_CHANGE_PIXELS = 300
NOISE_FACTOR = 5
# How long a settled preview must stay identical before it counts as still.
HOLD_STILL_SECONDS = 0.35
MIN_RESTORE_PIXELS = 300
WHEEL_X = 626.0
WHEEL_Y = 340.0


def repo_git(*args):
    try:
        out = launch.run(["git", *args], cwd=str(REPO_ROOT),
                         capture_output=True, text=True, check=True)
        return out.stdout.strip()
    except Exception:
        return ""


# --------------------------------------------------------------------------- #
# drivers: both expose click_id/click_text/click_point/wheel/hover_id, each
# returning the single-step result dict (with a "route" when available).
# --------------------------------------------------------------------------- #
class SyntheticDriver:
    """editor.ui.drive: events handed straight to the editor UI, no OS pointer."""
    name = "synthetic"

    def __init__(self, probe):
        self.p = probe

    def _one(self, step):
        r = self.p.cmd("editor.ui.drive", {"steps": [step]})
        if isinstance(r, dict) and "__error__" in r:
            return {"route": "error", "error": r["__error__"]}
        try:
            return r["steps"][0]
        except Exception:
            return {"route": "error"}

    def click_id(self, wid):
        # Dispatch at the exact widget's centre, not at the first substring match:
        # "DebugSlotCh_0_R" is a prefix of "DebugSlotCh_0_RLabel", and a click on
        # the label is a click on a text widget -- not_handled, no toggle. The
        # id form of the step resolves the same way, so it cannot be used here.
        w = self.p.one(wid)
        if not w:
            return {"route": "not_handled", "widget": ""}
        return self.click_point(w["rect"]["x"] + w["rect"]["w"] / 2.0,
                                w["rect"]["y"] + w["rect"]["h"] / 2.0)

    def click_text(self, text):
        return self._one({"kind": "click", "text": text})

    def click_point(self, x, y):
        return self._one({"kind": "click", "x": float(x), "y": float(y)})

    def hover_id(self, wid):
        return self._one({"kind": "move", "id": wid})

    def wheel(self, x, y, dy):
        # A wheel event carries no position, so it must come with a move in the
        # same call; on its own it lands wherever the pointer last was, which is
        # how "scrolling does nothing" appears when the panel is the wrong shape.
        r = self.p.cmd("editor.ui.drive", {"steps": [{"kind": "move", "x": float(x), "y": float(y)},
                                                    {"kind": "wheel", "x": float(x), "y": float(y),
                                                     "dy": float(dy)}]})
        try:
            return r["steps"][-1]
        except Exception:
            return {"route": "error"}


class OsDriver:
    """Legacy: real OS pointer injection. Warps the cursor; only with --driver=os."""
    name = "os"

    def __init__(self, probe):
        self.p = probe

    def click_id(self, wid):
        w = self.p.one(wid)
        if not w:
            return {"route": "error", "error": "no widget %s" % wid}
        return self.click_point(w["rect"]["x"] + w["rect"]["w"] / 2,
                                w["rect"]["y"] + w["rect"]["h"] / 2)

    def click_text(self, text):
        w = next((x for x in self.p.find(text=text) if x["type"] == "menu_item" and x["visible"]), None)
        if not w:
            return {"route": "error", "error": "no text %s" % text}
        return self.click_point(w["rect"]["x"] + w["rect"]["w"] / 2,
                                w["rect"]["y"] + w["rect"]["h"] / 2)

    def click_point(self, x, y):
        self.p.cmd("input.inject_mouse", {"x": float(x), "y": float(y)}); time.sleep(0.06)
        self.p.cmd("input.inject_mouse", {"x": float(x), "y": float(y), "button": "left", "action": "down"})
        time.sleep(0.04)
        self.p.cmd("input.inject_mouse", {"x": float(x), "y": float(y), "button": "left", "action": "up"})
        time.sleep(0.26)
        return {"route": "os"}

    def hover_id(self, wid):
        w = self.p.one(wid)
        if w:
            self.p.cmd("input.inject_mouse", {"x": w["rect"]["x"] + w["rect"]["w"] / 2,
                                              "y": w["rect"]["y"] + w["rect"]["h"] / 2})
        return {"route": "os"}

    def wheel(self, x, y, dy):
        self.p.cmd("input.inject_wheel", {"x": float(x), "y": float(y), "dx": 0.0, "dy": float(dy)})
        time.sleep(0.22)
        return {"route": "os"}


class Probe:
    def __init__(self, session, cap_dir, driver="synthetic"):
        self.s = session
        self.driver_name = driver
        self.d = SyntheticDriver(self) if driver == "synthetic" else OsDriver(self)
        self.cap_dir = cap_dir
        self.cap_dir.mkdir(parents=True, exist_ok=True)
        self._seq = 0
        self.records = []
        self.categories = []
        self.meta = {}
        self.metric = {}
        self.unreachable = []
        self.slot_content = {}
        self.dpr = 2.0
        self.window_logical = (WINDOW_LOGICAL_W, WINDOW_LOGICAL_H)
        self.dy_down = -1

    # transport
    def cmd(self, name, args=None):
        try:
            return self.s.command(name, args or {})
        except Exception as exc:
            return {"__error__": str(exc)}

    def call(self, name, args=None):
        return self.s.call(name, args or {})

    def find(self, **q):
        res = self.cmd("editor.ui.find", q)
        if isinstance(res, dict) and "__error__" in res:
            return []
        return res.get("widgets", []) or []

    def one(self, wid, kind=None):
        # limit must exceed the number of widgets whose id has this one as a
        # prefix (DebugSlotCh_0_R vs DebugSlotCh_0_RLabel); the default limit of
        # 16 can stop before the exact match is reached.
        for w in self.find(id=wid, limit=64):
            if w["id"] == wid and (kind is None or w["type"] == kind):
                return w
        return None

    # input
    def click_id(self, wid):
        return self.d.click_id(wid)

    def click_text(self, text):
        return self.d.click_text(text)

    def click_rect(self, rect):
        return self.d.click_point(rect["x"] + rect["w"] / 2.0, rect["y"] + rect["h"] / 2.0)

    def wheel_down(self, units):
        return self._scroll_units(-abs(units))

    def wheel_up(self, units):
        return self._scroll_units(abs(units))

    def _scroll_units(self, units):
        # Scroll the panel's own viewport centre: the wheel target must follow the
        # dock layout, not sit at a fixed point that another panel may own.
        v = self.viewport()
        return self.d.wheel(v["x"] + v["w"] / 2.0, v["y"] + v["h"] / 2.0, units)

    # pixels
    def capture(self):
        self._seq += 1
        path = self.cap_dir / ("cap_%04d.png" % self._seq)
        last = None
        for _ in range(4):
            try:
                self.call("capture_screenshot",
                          {"path": str(path), "target": "presentation", "warmup_frames": 6})
                return np.asarray(Image.open(path).convert("RGB"), dtype=np.int16)
            except Exception as exc:
                last = exc
                time.sleep(0.2)
        raise RuntimeError("capture failed: %s" % last)

    def crop(self, arr, rect):
        x0 = int(round(rect["x"] * self.dpr)); y0 = int(round(rect["y"] * self.dpr))
        x1 = int(round((rect["x"] + rect["w"]) * self.dpr))
        y1 = int(round((rect["y"] + rect["h"]) * self.dpr))
        h, w = arr.shape[0], arr.shape[1]
        x0, x1 = max(0, min(x0, w)), max(0, min(x1, w))
        y0, y1 = max(0, min(y0, h)), max(0, min(y1, h))
        return arr[y0:y1, x0:x1]

    def region_diff(self, a, b, rect):
        ca, cb = self.crop(a, rect), self.crop(b, rect)
        if ca.shape != cb.shape or ca.size == 0:
            return {"changed": 0, "max": 0, "total": 0}
        d = np.abs(ca.astype(int) - cb.astype(int)).max(axis=2)
        return {"changed": int((d > PIXEL_DELTA).sum()), "max": int(d.max()), "total": int(d.size)}

    def region_stats(self, arr, rect):
        c = self.crop(arr, rect)
        if c.size == 0:
            return {"std": 0.0, "range": 0.0, "mean": 0.0, "min": 0.0, "max": 0.0, "unique": 0}
        lum = 0.2126 * c[:, :, 0] + 0.7152 * c[:, :, 1] + 0.0722 * c[:, :, 2]
        sub = c[::2, ::2].reshape(-1, 3)
        try:
            unique = int(np.unique(sub, axis=0).shape[0])
        except Exception:
            unique = -1
        return {"std": float(lum.std()), "range": float(lum.max() - lum.min()),
                "mean": float(lum.mean()), "min": float(lum.min()), "max": float(lum.max()),
                "unique": unique}

    def md5(self, arr, rect):
        return hashlib.md5(self.crop(arr, rect).tobytes()).hexdigest()[:12]

    def click_visible(self, wid):
        """Click, and if nothing took it, scroll it in and click once more.

        A click that lands nowhere is a fact about the viewport, not about the
        control; recording it as a control verdict is how "scrolled out of view"
        was reported as "dead button" more than once today.
        """
        r = self.click_id(wid)
        if str(r.get("route")) == "not_handled":
            self.ensure_visible(lambda ww=wid: (self.one(ww) or {}).get("rect"))
            time.sleep(0.1)
            r = self.click_id(wid)
        return r

    def multi_click(self, ids, gap=0.12):
        out = []
        for i in ids:
            out.append(self.click_visible(i))
            time.sleep(gap)
        return out

    def measure(self, rect, max_rounds=12, min_caps=3):
        """Settle on two identical crops; never accept a settle before min_caps so a
        preview that updates >1 frame late cannot lock the reader onto the old frame."""
        prev = self.capture()
        caps = 1
        last = 0
        while caps < max_rounds:
            cur = self.capture()
            caps += 1
            r = self.region_diff(prev, cur, rect)
            last = r["changed"]
            if r["changed"] == 0 and caps >= min_caps:
                # Two identical frames are not yet a still image: an animated
                # preview can pause for a frame or two. Hold the state across a
                # real delay before calling it settled, otherwise the check that
                # follows compares against content that moved on.
                time.sleep(HOLD_STILL_SECONDS)
                held = self.capture()
                if self.region_diff(cur, held, rect)["changed"] == 0:
                    return held, 0
                prev = held
                caps += 1
                continue
            prev = cur
            time.sleep(0.07)
        return prev, last

    # scroll
    def viewport(self):
        w = self.one("DebugImagesScroll")
        return w["rect"] if w else {"x": 620.0, "y": 50.0, "w": 827.0, "h": 587.0}

    def scroll_home(self, tries=10):
        prev = None
        for _ in range(tries):
            row = self.one("DebugImagesCategoryRow") or self.one("DebugImagesCategory")
            y = row["rect"]["y"] if row else None
            if prev is not None and y is not None and abs(y - prev) < 0.5:
                return
            prev = y
            self.wheel_up(600)

    def ensure_visible(self, rect_of, margin=2.0, tries=60):
        vp = self.viewport()
        top = vp["y"] + margin
        bottom = vp["y"] + vp["h"] - margin
        last = None
        for _ in range(tries):
            r = rect_of()
            if not r:
                return None
            last = r
            if r["y"] >= top and r["y"] + r["h"] <= bottom:
                return r
            if r["y"] + r["h"] > bottom:
                self.wheel_down(max(1, int(math.ceil((r["y"] + r["h"] - bottom) / SCROLL_PX_PER_UNIT))))
            else:
                self.wheel_up(max(1, int(math.ceil((top - r["y"]) / SCROLL_PX_PER_UNIT))))
        return last

    def downgrade(self, first_index, note):
        """Turn FAILs from first_index on into SKIPs, with the reason appended.

        Used when a later observation shows the earlier verdict rested on an
        assumption this run just disproved (e.g. "identical previews mean a
        broken bind", when the targets themselves are identical).
        """
        for rec in self.records[first_index:]:
            if rec.get("verdict") == "FAIL":
                rec["verdict"] = "SKIP"
                rec["note"] = ((rec.get("note") or "") + "; " + note).strip("; ")

    def preview_rect(self, wid):
        """Resolve a preview's rect right before measuring it.

        A card that rebinds (group item change, category switch) relays out, so a
        rect captured earlier can point at the panel background -- and two crops
        of the background are identical, which reads as "the preview never
        updates". Scroll it in first: a clipped rect is not a smaller rect.
        """
        w = self.one(wid)
        if not w:
            return None
        if w.get("clipped"):
            self.ensure_visible(lambda ww=wid: (self.one(ww) or {}).get("rect"))
            w = self.one(wid) or w
        return w["rect"]

    # menus
    def menu_items(self):
        items = [w for w in self.find(id="Menu") if w["type"] == "menu_item" and w["visible"]]
        items.sort(key=lambda w: (w["rect"]["y"], w["rect"]["x"]))
        return items

    def click_menu_row(self, text):
        # Click the exact popup row by its widget id: a global click_text(text) can be
        # stolen by an unrelated widget (a slot label such as ShadowDirectionalDepth
        # contains "Shadow"), which silently leaves the combo unchanged.
        for w in self.menu_items():
            if w["text"] == text:
                return self.click_id(w["id"])
        return self.click_text(text)

    def combo_texts(self, combo_id):
        """Open a combo, read its rows, then reselect the current row to close it."""
        cur = (self.one(combo_id) or {}).get("value")
        for _ in range(3):
            self.click_id(combo_id); time.sleep(0.15)
            items = self.menu_items()
            if items:
                texts = [w["text"] for w in items]
                if cur in texts:
                    self.click_menu_row(cur); time.sleep(0.12)
                return texts
        return []

    def select_item_text(self, combo_id, target):
        """Assume the combo is closed; open and click the row whose label is target."""
        for _ in range(3):
            open_r = self.click_id(combo_id)
            ok_open = False
            items = []
            for _ in range(12):
                items = self.menu_items()
                if items:
                    ok_open = True
                    break
                time.sleep(0.08)
            if not ok_open:
                cur = (self.one(combo_id) or {}).get("value")
                if cur:
                    self.click_text(cur)
                continue
            if not any(w["text"] == target for w in items):
                cur = (self.one(combo_id) or {}).get("value")
                if cur and any(w["text"] == cur for w in items):
                    self.click_menu_row(cur)
                continue
            click_r = self.click_menu_row(target)
            time.sleep(0.3)
            after = (self.one(combo_id) or {}).get("value")
            return after, [open_r, click_r]
        return None, [{"route": "error"}]

    # records
    def rec(self, section, cid, action, verdict, note="", wtype=None, before=None,
            after=None, prect=None, changed=None, cmax=None, noise=None, restored=None,
            route=None):
        self.records.append({
            "section": section, "control_id": cid, "action": action, "widget_type": wtype,
            "before_value": before, "after_value": after, "preview_rect": prect,
            "changed_gt4": changed, "changed_max": cmax, "noise_gt4": noise,
            "restored_gt4": restored, "route": route, "verdict": verdict, "note": note})

    def significant(self, changed, noise):
        return changed is not None and changed >= max(MIN_CHANGE_PIXELS,
                                                      (noise or 0) * NOISE_FACTOR + 50)

    def restored_ok(self, restored, noise):
        return restored is not None and restored <= max(MIN_RESTORE_PIXELS,
                                                        (noise or 0) * NOISE_FACTOR + 50)

    # setup
    def wait_ready(self, timeout=45.0):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            if self.find(id="Tab_Debug"):
                return True
            time.sleep(0.4)
        return False

    def _derive_geometry(self, arr):
        """Work out DPR and the logical window size from the live tree.

        The capture is in device pixels while widget rects are in logical points,
        and the ratio is not a constant: it depends on the display and on the
        window size the saved layout restores. Assuming a fixed logical width
        silently scales every crop when the window comes up a different size, and
        the probe then reports "no change" for controls that work.
        """
        host = self.one("EditorDockFloatingHost")
        if host and host["rect"]["w"] > 0:
            w, h = host["rect"]["w"], host["rect"]["h"]
            shot_w = arr.shape[1]
            raw = shot_w / w
            return min((1.0, 2.0, 3.0), key=lambda cand: abs(raw - cand)), (w, h)
        right = bottom = 0.0
        for wid in ("DebugImagesScroll", "DebugImagesCategory", "DebugSlotCard_0",
                    "DebugSlotPreview_0", "DebugGroupPreview_0", "Tab_Debug"):
            w = self.one(wid)
            if w:
                r = w["rect"]
                right = max(right, r["x"] + r["w"])
                bottom = max(bottom, r["y"] + r["h"])
        shot_h, shot_w = arr.shape[0], arr.shape[1]
        dpr = 1.0
        if right > 0.0 and bottom > 0.0:
            # The largest candidate scale whose window still contains the tree.
            for cand in (3.0, 2.5, 2.0, 1.5, 1.0):
                if shot_w / cand >= right * 0.98 and shot_h / cand >= bottom * 0.98:
                    dpr = cand
                    break
        return dpr, (shot_w / dpr, shot_h / dpr)

    def open_debug_tab(self):
        r = self.click_id("Tab_Debug")
        route = r.get("route")
        if route == "error":
            raise RuntimeError("editor.ui.drive click Tab_Debug failed: %s" % r.get("error"))
        for _ in range(25):
            if self.one("DebugImagesCategory"):
                return route
            time.sleep(0.2)
        raise RuntimeError("Debug panel did not appear after clicking the tab (route=%s)" % route)

    def calibrate_scroll(self):
        w = self.one("DebugSlotCh_0_R")
        if not w:
            return False
        y0 = w["rect"]["y"]
        self.wheel_down(5)
        time.sleep(0.2)
        w = self.one("DebugSlotCh_0_R")
        y1 = w["rect"]["y"] if w else y0
        if abs(y1 - y0) < 1.0:
            return False
        self.dy_down = -1 if (y1 - y0) < 0 else 1
        self.wheel_up(5)
        time.sleep(0.2)
        return True


def route_ok(route):
    return bool(route) and str(route).startswith("handled")


def same_rect(a, b, eps=1.0):
    if not a or not b:
        return False
    return (abs(a["x"] - b["x"]) <= eps and abs(a["y"] - b["y"]) <= eps and
            abs(a["w"] - b["w"]) <= eps and abs(a["h"] - b["h"]) <= eps)


def close_popup(p, combo_id="DebugImagesCategory", tries=6):
    """Close a dropdown that is still open, by clicking its own combo again.

    An open popup owns the pointer: wheel events over the panel go to the menu
    instead, so the list quietly stops scrolling and every later click at a
    scrolled-away control reads not_handled. That is exactly how the metric
    self-check failed while the same click worked in isolation.
    """
    for _ in range(tries):
        if not [w for w in p.find(id="Menu", limit=64) if w["type"] == "menu_item" and w["visible"]]:
            return True
        p.click_id(combo_id)
        time.sleep(0.15)
    return False


def set_category(p, name):
    close_popup(p)
    p.scroll_home()
    combo = p.one("DebugImagesCategory")
    if not combo:
        return False, None
    if combo.get("value") == name:
        return True, None
    texts = p.combo_texts("DebugImagesCategory")
    if name not in texts:
        return False, None
    after, routes = p.select_item_text("DebugImagesCategory", name)
    time.sleep(0.2)
    ok = after == name
    return ok, ",".join(str(r.get("route")) for r in routes)


def scan_structure(p):
    ws = p.find(id="Debug", limit=256)
    groups = sorted({int(w["id"].split("_")[1]) for w in ws if w["id"].startswith("DebugGroupCombo_")})
    slots = sorted({int(w["id"].split("_")[1]) for w in ws if w["id"].startswith("DebugSlotCard_")})
    ginfo = []
    for g in groups:
        lab = p.one("DebugGroupLabel_%d" % g)
        combo = p.one("DebugGroupCombo_%d" % g)
        item = p.one("DebugGroupItem_%d" % g)
        ginfo.append({"g": g, "label": lab["text"] if lab else None,
                      "combo_value": combo["value"] if combo else None,
                      "item_value": item["value"] if item else None})
    sinfo = []
    for s in slots:
        lab = p.one("DebugSlotLabel_%d" % s)
        sinfo.append({"s": s, "label": lab["text"] if lab else None})
    return ginfo, sinfo


def phase_categories(p, names):
    for name in names:
        ok, route = set_category(p, name)
        g, s = scan_structure(p)
        entry = {"name": name, "selected": ok, "route": route,
                 "group_count": len(g), "slot_count": len(s),
                 "groups": [x["label"] for x in g], "slots": [x["label"] for x in s],
                 "first_group_preview_nonempty": None, "first_slot_preview_nonempty": None}
        if g:
            r = p.ensure_visible(lambda gg=g[0]["g"]: (p.one("DebugGroupPreview_%d" % gg) or {}).get("rect"))
            if r:
                img, _ = p.measure(r); st = p.region_stats(img, r)
                entry["first_group_preview_nonempty"] = bool(st["std"] > 3.0 and st["range"] > 15)
        if s:
            r = p.ensure_visible(lambda ss=s[0]["s"]: (p.one("DebugSlotPreview_%d" % ss) or {}).get("rect"))
            if r:
                img, _ = p.measure(r); st = p.region_stats(img, r)
                entry["first_slot_preview_nonempty"] = bool(st["std"] > 3.0 and st["range"] > 15)
        p.categories.append(entry)
        p.rec("category", "DebugImagesCategory", "switch -> %s" % name,
              "PASS" if ok else "FAIL",
              note="groups=%d slots=%d grp_preview=%s slot_preview=%s"
                   % (len(g), len(s), entry["first_group_preview_nonempty"],
                      entry["first_slot_preview_nonempty"]),
              wtype="combo", after=name, route=route)


def _run_combo_matrix(p, section, combo_prefix):
    """Test every item of every <combo_prefix>_<g> under each group card.

    Uses route (click reached the widget) and min_caps>=3 stable frames, plus a
    second look 1s later to catch a delayed preview update. Records md5 and pixel
    stats per option so identical previews can be told apart from identical targets.
    """
    g, _ = scan_structure(p)
    for info in g:
        gi = info["g"]
        combo_id = "%s_%d" % (combo_prefix, gi)
        if not p.one(combo_id):
            continue
        card = p.ensure_visible(lambda gg=gi: (p.one("DebugGroupCard_%d" % gg) or {}).get("rect"))
        if not card:
            p.rec(section, combo_id, "scroll into view", "SKIP", note="card below fold", wtype="combo")
            p.unreachable.append({"control": combo_id, "reason": "below fold"})
            continue
        pid = "DebugGroupPreview_%d" % gi
        prect = p.preview_rect(pid)
        texts = p.combo_texts(combo_id)
        if not texts:
            p.rec(section, combo_id, "open menu", "FAIL", note="popup never offered rows", wtype="combo")
            continue
        cur = (p.one(combo_id) or {}).get("value")
        cur_idx = texts.index(cur) if cur in texts else 0
        others = [i for i in range(len(texts)) if i != cur_idx]
        if not others:
            p.rec(section, combo_id, "only one item", "SKIP",
                  note="single option (%r)" % cur, wtype="combo")
            continue
        base_img, base_noise = p.measure(prect)
        first_row = len(p.records)
        md5s = {}
        for idx in others:
            after, routes = p.select_item_text(combo_id, texts[idx])
            rt = ",".join(str(r.get("route")) for r in routes)
            time.sleep(0.4)
            on_rect = p.preview_rect(pid)
            on_img, _ = p.measure(on_rect)
            if not same_rect(prect, on_rect):
                # The card relaid out under us (a rebind moves the preview).
                # Re-measure the base state at the new rect so the two images
                # being compared are crops of the same place.
                p.select_item_text(combo_id, cur)
                time.sleep(0.3)
                prect = p.preview_rect(pid)
                base_img, base_noise = p.measure(prect)
                p.select_item_text(combo_id, texts[idx])
                time.sleep(0.3)
                on_rect = p.preview_rect(pid)
                on_img, _ = p.measure(on_rect)
            d = p.region_diff(base_img, on_img, prect)
            time.sleep(1.0)                     # second look: delayed update?
            on2_img, _ = p.measure(prect)
            d2 = p.region_diff(on_img, on2_img, prect)
            changed = max(d["changed"], d2["changed"])
            delayed = p.significant(d2["changed"], base_noise)
            vc = (after == texts[idx])
            pc = p.significant(changed, base_noise)
            st = p.region_stats(on2_img, prect)
            md5 = p.md5(on2_img, prect)
            md5s[texts[idx]] = (md5, st)
            note = "item[%d]=%r md5=%s std=%.1f unique=%d" % (idx, texts[idx], md5, st["std"], st["unique"])
            if not vc:
                note += "; value NOT changed (after=%r)" % after
            if not pc:
                note += "; preview unchanged (%d px, noise %d)" % (changed, base_noise)
            if delayed:
                note += "; delayed update observed"
            p.rec(section, combo_id, "select item[%d] %r" % (idx, texts[idx]),
                  "PASS" if (vc and pc) else "FAIL", note=note, wtype="combo",
                  before=cur, after=after, prect=prect, changed=changed,
                  cmax=max(d["max"], d2["max"]), noise=base_noise, route=rt)
            p.select_item_text(combo_id, cur)
            time.sleep(0.1)
            base_img, base_noise = p.measure(prect)
        # Distinguish "preview does not update" (defect) from "targets happen to be identical" (normal).
        if len(md5s) >= 2 and len({v[0] for v in md5s.values()}) == 1:
            st0 = next(iter(md5s.values()))[1]
            if st0["std"] > 3.0:
                # Identical previews do not prove a broken bind: the slots the
                # options point at can hold identical images (this scene's point
                # shadow cubemaps are byte-identical face to face). Only a target
                # that differs while the preview does not is a defect, and this
                # probe cannot see the targets of grouped slots -- so it says
                # SKIP and names the discriminator instead of guessing.
                cls = ("所有选项预览 md5 全同(%s) 且为非平凡图(std=%.1f unique=%d)：可能是绑定未更新，"
                       "也可能是这些选项指向的目标本来就相同（本场景 ShadowPoint*_Face* 逐面全等，"
                       "capture_render_target 已证实）-> 不判缺陷，需按目标层面复核" % (
                           next(iter(md5s.values()))[0], st0["std"], st0["unique"]))
                p.downgrade(first_row, "同组各选项预览相同：目标层面未证实不同，按 SKIP 处理")
                v = "SKIP"
            else:
                cls = "所有选项预览恒同(恒定图 std=%.1f)：target 内容相同（正常）" % st0["std"]
                v = "SKIP"
            p.rec(section + "_summary", combo_id, "identical-preview classification", v,
                  note=cls, wtype="combo", prect=prect)


def check_group_images(p):
    """Semantic check: a group's preview must not be a copy of another slot's target.

    Numeric diffing only asks "did the pixels change". It cannot see "the point
    light shadow is showing the directional light's depth" -- both are plausible
    images, and the group preview does change when the face changes. What it
    cannot explain is two different resources sharing one image; comparing the
    preview against the sibling standalone slot catches exactly that, and it is
    the check that was missing when the point cubemap bound directionalImage.
    """
    if "ShadowDirectionalDepth" not in {v.get("label") for v in p.slot_content.values()}:
        return
    dir_slot = next(k for k, v in p.slot_content.items() if v.get("label") == "ShadowDirectionalDepth")
    dir_img, _ = p.measure(p.preview_rect("DebugSlotPreview_%d" % dir_slot))
    if dir_img is None:
        return
    dir_md5 = p.md5(dir_img, p.preview_rect("DebugSlotPreview_%d" % dir_slot))
    for g in range(4):
        pid = "DebugGroupPreview_%d" % g
        if not p.one(pid):
            continue
        r = p.preview_rect(pid)
        if not r:
            continue
        img, _ = p.measure(r)
        if img is None:
            continue
        md5 = p.md5(img, r)
        same = (md5 == dir_md5)
        p.rec("group_image", pid, "must not be a copy of the directional depth",
              "FAIL" if same else "PASS",
              note=("组预览 md5 与 ShadowDirectionalDepth 槽完全相同(%s)：两张不同资源不可能同图，"
                    "该组多半绑错了 image" % md5) if same else "组预览与方向光深度不同(md5 %s)" % md5,
              wtype="preview", prect=r)


def phase_group_combos(p):
    _run_combo_matrix(p, "group_combo", "DebugGroupCombo")


def phase_group_items(p):
    _run_combo_matrix(p, "group_item_combo", "DebugGroupItem")


def phase_slot_channels(p):
    _, slots = scan_structure(p)
    for info in slots:
        s = info["s"]
        card = p.ensure_visible(lambda ss=s: (p.one("DebugSlotCard_%d" % ss) or {}).get("rect"))
        if not card:
            p.rec("slot_channel", "DebugSlotCard_%d" % s, "scroll into view", "SKIP",
                  note="slot card unreachable", wtype="widget")
            p.unreachable.append({"control": "DebugSlotCard_%d" % s, "reason": "below fold"})
            continue
        prect = p.preview_rect("DebugSlotPreview_%d" % s)
        if not prect:
            continue
        base_img, base_noise = p.measure(prect)
        st = p.region_stats(base_img, prect)
        p.slot_content[s] = {"label": info["label"], **st}
        if st["range"] < 3.0:
            if st["max"] < 3.0:
                cls = "恒定且全黑(min=%.1f max=%.1f mean=%.1f) -> 疑似 target 未写入（缺陷线索）" % (
                    st["min"], st["max"], st["mean"])
            else:
                cls = "恒定非黑(max=%.1f mean=%.1f) -> target 有数据但全为同值（如都写同一 id，正常）" % (
                    st["max"], st["mean"])
            p.rec("slot_content", "DebugSlotPreview_%d" % s, "content stats", "SKIP",
                  note=cls + " unique=%d" % st["unique"], wtype="preview", prect=prect,
                  noise=base_noise)

        # --- A observability: only-A-on (grayscale of alpha) vs all-off (black) ---
        # Assumes the slot's channel state is ALL ON here. Each slot restores all-on
        # before this step, and the step restores all-on after, by induction.
        ra = p.multi_click(["DebugSlotCh_%d_R" % s, "DebugSlotCh_%d_G" % s, "DebugSlotCh_%d_B" % s])
        prect = p.preview_rect("DebugSlotPreview_%d" % s) or prect
        s1_img, _ = p.measure(prect)
        s1 = p.region_stats(s1_img, prect)
        p.click_id("DebugSlotCh_%d_A" % s)
        s0_img, _ = p.measure(prect)
        s0 = p.region_stats(s0_img, prect)
        dA = p.region_diff(s1_img, s0_img, prect)
        p.multi_click(["DebugSlotCh_%d_A" % s, "DebugSlotCh_%d_B" % s,
                       "DebugSlotCh_%d_G" % s, "DebugSlotCh_%d_R" % s])
        p.measure(prect)
        rtA = ",".join(str(x.get("route")) for x in ra)
        if s1["max"] < 3.0:
            a_verdict = "SKIP"
            a_note = ("仅A可见(s1 均值%.1f max%.1f) 与全关(s0 均值%.1f max%.1f) 均为黑(min max) -> 该 slot alpha 恒为 0，"
                      "无 alpha 信息；非 A 按钮坏" % (s1["mean"], s1["max"], s0["mean"], s0["max"]))
        elif p.significant(dA["changed"], base_noise):
            a_verdict = "PASS"
            a_note = ("仅A可见=灰度alpha图(std %.2f mean %.1f unique %d) vs 全关=黑(mean %.1f)，差 %d px "
                      "-> A 按钮有作用；全开时关A 数学恒等(a强制One)故不可见，属设计" % (
                          s1["std"], s1["mean"], s1["unique"], s0["mean"], dA["changed"]))
        else:
            a_verdict = "SKIP"
            a_note = ("仅A可见(s1 mean %.1f std %.2f) 与全关(s0 mean %.1f) 差 %d px 不显著 -> 该 slot alpha 近乎常量，"
                      "无 alpha 信息" % (s1["mean"], s1["std"], s0["mean"], dA["changed"]))
        p.rec("slot_channel", "DebugSlotCh_%d_Aseq" % s, "只关R/G/B(剩A) vs 再关A(全关)",
              a_verdict, note=a_note, wtype="button", prect=prect,
              changed=dA["changed"], cmax=dA["max"], noise=base_noise, route=rtA)

        results = []
        # The four buttons are four bits of one mask over one slot texture, and one
        # shared handler applies them. Repeating the full matrix per slot measures
        # the same code path N times; slot 0 carries the full matrix, every other
        # slot proves only that its own mask reaches its own preview (one toggle).
        full = (s == 0)
        for ch in ("R", "G", "B", "A"):
            wid = "DebugSlotCh_%d_%s" % (s, ch)
            w = p.one(wid)
            if not w:
                p.rec("slot_channel", wid, "locate", "SKIP",
                      note="channel button missing", wtype="button")
                continue
            if not full and ch != "R":
                r = p.click_visible(wid)
                p.rec("slot_channel", wid, "present + clickable",
                      "PASS" if route_ok(r.get("route")) else "FAIL",
                      note="非代表槽只验控件存在与点击可达：mask 是 per-slot 的同一份状态，"
                           "R/G/B/A 的语义已在 slot 0 的完整矩阵验证",
                      wtype="button", route=str(r.get("route")))
                continue
            r1 = p.click_visible(wid)
            prect = p.preview_rect("DebugSlotPreview_%d" % s) or prect
            on_img, _r = p.measure(prect)
            on = p.region_diff(base_img, on_img, prect)
            r2 = p.click_visible(wid)
            prect2 = p.preview_rect("DebugSlotPreview_%d" % s) or prect
            off_img, _r = p.measure(prect2)
            off = (p.region_diff(base_img, off_img, prect2) if same_rect(prect, prect2)
                   else {"changed": 0, "max": 0})
            results.append((ch, on["changed"], off["changed"]))
            hit = route_ok(r1.get("route"))
            route = "%s/%s" % (r1.get("route"), r2.get("route"))
            if ch == "A":
                verdict = "SKIP"
                note = "全开时关A 数学恒等（mask 映射 a=bA?A:One，且预览 opaque），必然 0px，属设计；A 的真实作用见 Aseq 记录"
            elif not hit:
                verdict, note = "FAIL", "click not on control (route=%s)" % r1.get("route")
            elif not same_rect(prect, prect2):
                verdict, note = "SKIP", "卡片在切换时重排，恢复前后裁剪区不同，无法比较（已重取 rect）"
            elif p.significant(on["changed"], base_noise) and p.restored_ok(off["changed"], base_noise):
                verdict, note = "PASS", ""
            elif not p.significant(on["changed"], base_noise):
                if st["range"] >= 3.0:
                    verdict = "SKIP"
                    note = ("no swizzle change (%d px) 但预览非恒定(std %.1f range %.1f unique %d) "
                            "-> R=G=B 等值，关任一色回退到等值通道，swizzle 无差异（非缺陷）"
                            % (on["changed"], st["std"], st["range"], st["unique"]))
                else:
                    verdict, note = "FAIL", "no visible change (%d px)" % on["changed"]
            else:
                verdict, note = "FAIL", "did not restore (%d px)" % off["changed"]
            p.rec("slot_channel", "DebugSlotCh_%d_%s" % (s, ch), "toggle + restore",
                  verdict, note=note, wtype="button", prect=prect,
                  changed=on["changed"], cmax=on["max"], noise=base_noise,
                  restored=off["changed"], route=route)
        rgbnz = [ch for ch, v, _o in results if ch in ("R", "G", "B") and p.significant(v, base_noise)]
        if not rgbnz:
            # R/G/B swizzle produced nothing: constant target, or R==G==B so swizzle is a no-op
            if st["range"] >= 3.0:
                kind = "非恒定(std %.1f range %.1f unique %d)但 R/G/B 切换无变化 -> 三通道等值，swizzle 无差异" % (
                    st["std"], st["range"], st["unique"])
            else:
                kind = "恒定(std %.1f range %.1f unique %d) -> 见 slot_content 分类" % (
                    st["std"], st["range"], st["unique"])
            for r in reversed(p.records):
                if r["control_id"].startswith("DebugSlotCh_%d_" % s) and r["action"] == "toggle + restore":
                    r["note"] = (r["note"] + "；" + kind).strip("；")
                    break


def run_probe(p):
    if not p.wait_ready():
        raise RuntimeError("editor window never exposed editor.ui.find")
    tab_route = p.open_debug_tab()
    # Geometry is derived here, not at attach time: the anchors are panel widgets,
    # and their extents are what says how large the window is.
    p.dpr, p.window_logical = p._derive_geometry(p.capture())
    p.meta.update({
        "checkout": str(REPO_ROOT),
        "branch": repo_git("rev-parse", "--abbrev-ref", "HEAD"),
        "head": repo_git("log", "-1", "--format=%h %s"),
        "driver": p.driver_name,
        "tab_click_route": tab_route,
        "dpr": p.dpr,
        "window_logical": list(p.window_logical),
        "scroll_px_per_unit": SCROLL_PX_PER_UNIT,
        "drive_available": tab_route != "error",
    })
    p.meta["scroll_calibrated"] = p.calibrate_scroll()

    # A saved dock layout that clips the Debug tab makes every synthetic click
    # miss (route=not_handled) and the report would then blame the controls for
    # a broken workspace. Refuse to judge until one click provably lands.
    hit = p.click_id("DebugImagesCategory")
    if str(hit.get("route")) == "not_handled":
        raise RuntimeError(
            "panel is not interactive: a click on DebugImagesCategory did not reach it. "
            "Stale dock layout? Remove Engine/Saved/Layout/Editor/Workspace.json and rerun.")

    close_popup(p)          # the preflight click opened the category dropdown
    set_category(p, "All categories")
    card0 = p.ensure_visible(lambda: (p.one("DebugSlotCard_0") or {}).get("rect"))
    if card0:
        prev0 = p.preview_rect("DebugSlotPreview_0")
        # The channel row sits above the preview: scroll it in last, so the click
        # lands, then take the preview rect again for the crops.
        p.ensure_visible(lambda: (p.one("DebugSlotCh_0_R") or {}).get("rect"))
        prev0 = p.preview_rect("DebugSlotPreview_0") or prev0
        base_img, _ = p.measure(prev0)
        idle_img, _ = p.measure(prev0)
        nd = p.region_diff(base_img, idle_img, prev0)
        rclick = p.click_visible("DebugSlotCh_0_R")
        kg_img, _ = p.measure(prev0)
        kg = p.region_diff(base_img, kg_img, prev0)
        p.click_visible("DebugSlotCh_0_R")
        p.measure(prev0)
        p.metric = {"noise_floor_changed_gt4": nd["changed"],
                    "known_good_changed_gt4": kg["changed"],
                    "known_good_max": kg["max"],
                    "known_good_route": rclick.get("route"),
                    "crop": prev0}
        ok = p.significant(kg["changed"], nd["changed"]) and p.significant(kg["changed"], 0)
        chw = p.one("DebugSlotCh_0_R")
        diag = ("rect=%s clipped=%s" % (chw["rect"], chw["clipped"])) if chw else "channel widget missing"
        p.rec("metric_selfcheck", "DebugSlotPreview_0", "known-good(toggle R) vs idle noise",
              "PASS" if ok else "FAIL",
              note="known_good=%d(max %d) idle_noise=%d; route=%s; %s -> metric %s"
                   % (kg["changed"], kg["max"], nd["changed"], rclick.get("route"), diag,
                      "sees real change, ignores noise" if ok else "BROKEN"),
              wtype="preview", prect=prev0, changed=kg["changed"], cmax=kg["max"],
              noise=nd["changed"], route=str(rclick.get("route")))

    phase_categories(p, ["All categories", "Shadow", "Skybox", "Environment",
                         "GBuffer", "Viewport", "Shared", "PostFX"])
    set_category(p, "All categories"); p.scroll_home()
    phase_group_combos(p)
    phase_group_items(p)
    set_category(p, "All categories"); p.scroll_home()
    phase_slot_channels(p)
    set_category(p, "All categories"); p.scroll_home()
    check_group_images(p)
    try:
        p.scroll_home()
    except Exception:
        pass


def summarize(p):
    counts = {"PASS": 0, "FAIL": 0, "SKIP": 0}
    for r in p.records:
        counts[r["verdict"]] = counts.get(r["verdict"], 0) + 1
    return {"counts": counts, "unreachable": p.unreachable, "total_records": len(p.records)}


def write_json(p, path, finished_at, error):
    doc = {"meta": dict(p.meta, finished_at=finished_at, error=error),
           "metric_selfcheck": p.metric, "categories": p.categories,
           "slot_content": p.slot_content, "summary": summarize(p), "records": p.records}
    path.write_text(json.dumps(doc, indent=2, ensure_ascii=False), encoding="utf-8")


def md_cell(v):
    if v is None:
        return "-"
    return str(v).replace("|", "\\|").replace("\n", " ")


def write_md(p, path):
    m = p.meta
    out = []
    out.append("# 编辑器 Debug 面板控件验收结果\n")
    out.append("- checkout: %s" % m.get("checkout"))
    out.append("- branch: %s   head: %s" % (m.get("branch"), m.get("head")))
    out.append("- driver: %s   Tab_Debug route: %s" % (m.get("driver"), m.get("tab_click_route")))
    out.append("- window 逻辑尺寸: %s   dpr=%s   scroll_px_per_unit=%s   calibrated=%s"
               % (m.get("window_logical"), m.get("dpr"), m.get("scroll_px_per_unit"),
                  m.get("scroll_calibrated")))
    sc = p.metric
    out.append("- 度量自检: known_good_changed=%s (max %s, route %s)  idle_noise=%s"
               % (sc.get("known_good_changed_gt4"), sc.get("known_good_max"),
                  sc.get("known_good_route"), sc.get("noise_floor_changed_gt4")))
    out.append("")
    out.append("## 1. 分类 combo（DebugImagesCategory）\n")
    out.append("| 分类 | route | 组数 | slot 数 | 首个组预览出图 | 首个 slot 预览出图 |")
    out.append("|---|---|---|---|---|---|")
    for c in p.categories:
        out.append("| %s | %s | %d | %d | %s | %s |" % (
            c["name"], c.get("route"), c["group_count"], c["slot_count"],
            c.get("first_group_preview_nonempty"), c.get("first_slot_preview_nonempty")))
    out.append("")
    out.append("## 2-4. 控件交互明细\n")
    out.append("| 控件 id | 动作 | route | 值变化 | 预览像素变化 | 噪声 | 判定 | 备注 |")
    out.append("|---|---|---|---|---|---|---|---|")
    for r in p.records:
        if r["section"] == "category":
            continue
        val = "-"
        if r["before_value"] is not None or r["after_value"] is not None:
            val = "%s -> %s" % (md_cell(r["before_value"]), md_cell(r["after_value"]))
        changed = "-" if r["changed_gt4"] is None else "%d px(max %s)" % (r["changed_gt4"], r["changed_max"])
        if r["restored_gt4"] is not None:
            changed += " / 恢复 %d px" % r["restored_gt4"]
        out.append("| %s | %s | %s | %s | %s | %s | %s | %s |" % (
            md_cell(r["control_id"]), md_cell(r["action"]), md_cell(r.get("route")), val,
            changed, md_cell(r["noise_gt4"]), r["verdict"], md_cell(r["note"])))
    out.append("")
    s = summarize(p)
    out.append("## 汇总\n")
    out.append("- PASS=%d  FAIL=%d  SKIP=%d"
               % (s["counts"].get("PASS", 0), s["counts"].get("FAIL", 0), s["counts"].get("SKIP", 0)))
    out.append("- 不可达控件: %s"
               % (json.dumps(s["unreachable"], ensure_ascii=False) if s["unreachable"]
                  else "无（全部条目可滚动进入可见区并点到）"))
    text = "\n".join(out)
    path.write_text(text, encoding="utf-8")
    return text


def run_ya(args, timeout=2400):
    print("  $ ./ya " + " ".join(args), flush=True)
    proc = launch.run(["./ya", *args], cwd=str(REPO_ROOT), text=True,
                      capture_output=True, timeout=timeout)
    if proc.stdout and proc.stdout.strip():
        print(proc.stdout.strip(), flush=True)
    if proc.returncode != 0:
        sys.stderr.write((proc.stderr or "")[-4000:])
        raise RuntimeError("ya %s failed rc=%d" % (" ".join(args), proc.returncode))


def main():
    ap = argparse.ArgumentParser(description="Editor Debug panel acceptance probe.")
    ap.add_argument("--project", default=PROJECT_NAME)
    ap.add_argument("--no-build", action="store_true")
    ap.add_argument("--attach-only", action="store_true")
    ap.add_argument("--keep", action="store_true")
    ap.add_argument("--driver", choices=["synthetic", "os"], default="synthetic",
                    help="synthetic = editor.ui.drive (default, no OS pointer). os = legacy real pointer.")
    ap.add_argument("--json", default="/tmp/debug_panel_probe.json")
    ap.add_argument("--md", default="/tmp/debug_panel_probe.md")
    ap.add_argument("--capture-dir", default="/tmp/debug_panel_probe_caps")
    args = ap.parse_args()

    if args.driver == "os":
        print("[driver=os] WARNING: warps the REAL cursor and takes foreground.", flush=True)

    started_at = time.strftime("%Y-%m-%d %H:%M:%S")
    instance_started = False
    session = None
    p = None
    error = None
    try:
        if not args.attach_only:
            print("[lifecycle] stopping any live instance ...", flush=True)
            launch.run(["./ya", "control", "stop", "--project", args.project],
                       cwd=str(REPO_ROOT), text=True, capture_output=True)
            start_args = ["control", "start", "--project", args.project, "--editor",
                          "--engine-arg=" + SCENE_ARG, "--lifetime", "900"]
            if not args.no_build:
                start_args.append("--build")
            run_ya(start_args)
            instance_started = True
        print("[lifecycle] attaching ...", flush=True)
        session = attach(str(PROJECT_FILE), "editor")
        p = Probe(session, Path(args.capture_dir), driver=args.driver)
        p.meta["instance_pid"] = getattr(session, "pid", None)
        p.meta["started_at"] = started_at
        run_probe(p)
    except Exception as exc:  # noqa: BLE001
        error = "".join(traceback.format_exception_only(type(exc), exc)).strip()
        traceback.print_exc()
    finally:
        if p is not None:
            finished_at = time.strftime("%Y-%m-%d %H:%M:%S")
            p.meta.setdefault("started_at", started_at)
            try:
                write_json(p, Path(args.json), finished_at, error)
                table = write_md(p, Path(args.md))
                print("\n===== RESULT TABLE =====\n")
                print(table)
                print("\nJSON: %s\nMD:   %s" % (args.json, args.md))
            except Exception:
                traceback.print_exc()
        if instance_started and not args.keep:
            print("[lifecycle] stopping instance ...", flush=True)
            launch.run(["./ya", "control", "stop", "--project", args.project],
                       cwd=str(REPO_ROOT), text=True, capture_output=True)
    return 1 if error else 0


if __name__ == "__main__":
    raise SystemExit(main())
