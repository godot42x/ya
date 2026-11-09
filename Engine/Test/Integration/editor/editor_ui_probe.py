"""Drive the editor's own UI with injected input and prove the anti-aliasing combo
reaches every mode.

Every step is a real pointer/key event at a rect the window's widget tree reported
(`ui.find`), so a picture taken afterwards is evidence that the *control* works, not
that a setter does.

    python3 Engine/Test/Integration/editor/editor_ui_probe.py --project HelloMaterial
    python3 Engine/Test/Integration/editor/editor_ui_probe.py --project HelloMaterial --out /tmp/aa --attempts 5

It attaches to a live control instance (start one with `./ya control start ...`);
that keeps the long-running editor out of this script's lifetime.

The popup is the flaky part: after a long session of driving it, an injected click
sometimes does not open the menu. This retries a bounded number of times *and
re-checks the tree between attempts*, printing what each attempt saw. If every
attempt fails it exits non-zero with the diagnostics -- it never retries until
something turns green.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import sys
import time
from pathlib import Path

from ya_tools.control import Session as EngineSession, SessionError, attach
from ya_tools.paths import REPO_ROOT as ROOT


class ProbeError(RuntimeError):
    """A step that could not be completed, carrying what the tree said at the time."""

    def __init__(self, message: str, diagnostics: dict | None = None):
        super().__init__(message)
        self.diagnostics = diagnostics or {}


class Session:
    """Automation control port of one live editor instance."""

    def __init__(self, engine: EngineSession):
        self.engine = engine

    def call(self, method: str, params: dict | None = None) -> dict:
        try:
            return self.engine.call(method, params or {})
        except (RuntimeError, OSError) as exc:
            return {"error": str(exc)}

    def command(self, name: str, args: dict | None = None) -> dict:
        return self.engine.command(name, args or {})

    def find(self, **query) -> list[dict]:
        return self.command("ui.find", query).get("widgets", []) or []

    def one(self, **query) -> dict | None:
        matches = self.find(**query)
        return matches[0] if matches else None

    def widget(self, widget_id: str, kind: str | None = None) -> dict | None:
        """The match of one kind: an id can name a row and the control inside it."""
        return next((w for w in self.find(id=widget_id)
                     if kind is None or w["type"] == kind), None)

    def pointer(self) -> dict:
        return self.command("input.get_mouse_position", {})

    def move(self, x: float, y: float) -> None:
        self.command("input.inject_mouse", {"x": x, "y": y})

    def click(self, x: float, y: float) -> None:
        self.move(x, y)
        time.sleep(0.08)
        self.command("input.inject_mouse", {"x": x, "y": y, "button": "left", "action": "down"})
        time.sleep(0.05)
        self.command("input.inject_mouse", {"x": x, "y": y, "button": "left", "action": "up"})
        time.sleep(0.20)

    def click_rect(self, rect: dict) -> None:
        self.click(rect["x"] + rect["w"] / 2.0, rect["y"] + rect["h"] / 2.0)

    def release_left(self, x: float, y: float) -> None:
        """An explicit release: the pointer session keeps a press until it sees one."""
        self.command("input.inject_mouse", {"x": x, "y": y, "button": "left", "action": "up"})

    def key(self, name: str) -> None:
        self.command("input.inject_key", {"key": name, "action": "down"})
        time.sleep(0.03)
        self.command("input.inject_key", {"key": name, "action": "up"})
        time.sleep(0.15)

    def wheel(self, x: float, y: float, delta_y: float) -> None:
        self.command("input.inject_wheel", {"x": x, "y": y, "deltaX": 0.0, "deltaY": delta_y})
        time.sleep(0.05)

    def screenshot(self, path: Path, target: str = "viewport", warmup: int = 20) -> dict:
        return self.call("capture_screenshot",
                         {"path": str(path), "target": target, "warmup_frames": warmup})


def md5_of(path: Path) -> str:
    digest = hashlib.md5()
    with path.open("rb") as handle:
        for chunk in iter(lambda: handle.read(1 << 20), b""):
            digest.update(chunk)
    return digest.hexdigest()


def pixel_diff(left: Path, right: Path) -> dict:
    """Changed-pixel counts; md5s stand on their own if Pillow/numpy are missing."""
    try:
        import numpy as np
        from PIL import Image
    except ImportError:
        return {"available": False, "reason": "numpy/Pillow missing"}
    a = np.asarray(Image.open(left).convert("RGB"), dtype=np.int16)
    b = np.asarray(Image.open(right).convert("RGB"), dtype=np.int16)
    if a.shape != b.shape:
        return {"available": False, "reason": "size differs", "sizes": [a.shape, b.shape]}
    diff = np.abs(a - b).max(axis=2)
    return {"available": True, "changed_gt4": int((diff > 4).sum()),
            "changed_gt8": int((diff > 8).sum()), "max": int(diff.max())}


def ensure_fully_visible(session: Session, widget_id: str, window_bottom: float,
                         verbose: bool = True) -> dict:
    """Scroll until the widget is on screen *and* fully inside the window.

    Partly visible is not clickable: a click at the centre of a rect whose bottom
    hangs past the window edge lands outside it. Both facts come from ui.find, so no
    pointer position is guessed.
    """
    widget = session.one(id=widget_id)
    for step in range(240):
        widget = session.widget(widget_id)
        if not widget:
            break
        rect = widget["rect"]
        if widget["visible"] and rect["y"] + rect["h"] <= window_bottom - 2.0:
            if verbose:
                print(f"  visible after {step} wheel events: y={rect['y']:.1f} "
                      f"bottom={rect['y'] + rect['h']:.1f}")
            return widget
        session.wheel(545.0, 640.0, -1.0)
    return widget or {}


def open_menu(session: Session, combo_id: str, label: str, attempts: int) -> tuple[dict, dict]:
    """Open the combo and return the row labelled `label`.

    Waits for the tree to show the row rather than sleeping a fixed time, retries a
    bounded number of times, records what every attempt saw, and -- when an attempt
    failed -- sends one explicit release before the next: a press the pointer session
    never saw released is exactly what makes the following click a no-op.
    """
    log: list[dict] = []
    sent_release = False
    for attempt in range(1, attempts + 1):
        combo = session.widget(combo_id, "combo")
        if not combo:
            raise ProbeError(f"combo {combo_id!r} disappeared", {"attempts": log})
        session.click_rect(combo["rect"])

        item = None
        for _ in range(12):
            item = next((w for w in session.find(text=label) if w["type"] == "menu_item"), None)
            if item is not None and item.get("visible"):
                break
            item = None
            time.sleep(0.10)

        state = {"attempt": attempt,
                 "combo": {k: combo.get(k) for k in ("value", "enabled", "visible")},
                 "menu_item": ({"text": item.get("text"), "enabled": item.get("enabled"),
                                "visible": item.get("visible")} if item else None),
                 "pointer": session.pointer()}
        log.append(state)
        print(f"  open attempt {attempt}: {json.dumps(state)}")
        if item is not None:
            return item, {"attempts": log, "sent_explicit_release": sent_release}

        # Nothing opened. Clear a possibly stuck press, then let the next attempt
        # try again; note whether that is what fixed it, because that would mean the
        # press/release path is the bug rather than the popup.
        session.release_left(combo["rect"]["x"] + combo["rect"]["w"] / 2.0,
                             combo["rect"]["y"] + combo["rect"]["h"] / 2.0)
        time.sleep(0.15)
        sent_release = True

    diagnostics = {"attempts": log,
                   "combo_now": session.widget(combo_id, "combo"),
                   "rows_now": [w for w in session.find(text=label)],
                   "pointer_now": session.pointer(),
                   "sent_explicit_release": sent_release,
                   "note": "the pointer reads (0,0) by design: input.get_mouse_position polls "
                           "the OS pointer, not the injected one"}
    raise ProbeError(f"the popup never offered {label!r} after {attempts} attempts", diagnostics)


def wait_for_taa_available(session: Session, combo_id: str, pipeline: str,
                           timeout_seconds: float = 10.0) -> None:
    """Switch the pipeline, then wait until the popup offers TAA enabled.

    The pipeline switch is queued, so "asked for Forward" and "Forward is running"
    are different moments. Asking the tree is the only honest observer: the combo's
    rows carry what the running strategy can do, and both strategies now run all
    three modes, so "TAA is not offered" is a regression this probe reports instead
    of waiting through.
    """
    session.call("set_render_pipeline", {"target": pipeline})
    deadline = time.monotonic() + timeout_seconds
    last: dict = {}
    while time.monotonic() < deadline:
        try:
            item, _meta = open_menu(session, combo_id, "TAA", 1)
        except ProbeError as exc:
            last = exc.diagnostics
            time.sleep(0.20)
            continue
        last = {"taa_enabled": item.get("enabled")}
        session.key("Escape")
        time.sleep(0.15)
        if item.get("enabled"):
            print(f"  TAA is available: the {pipeline} pipeline is running")
            return
    raise ProbeError(f"TAA never became available on the {pipeline} pipeline",
                     {"last": last})


def select_mode(session: Session, combo_id: str, mode: str, attempts: int) -> None:
    combo = session.widget(combo_id, "combo")
    if not combo:
        raise ProbeError(f"combo {combo_id!r} not found")
    if combo.get("value") == mode:
        print(f"  already {mode}")
        return
    item, meta = open_menu(session, combo_id, mode, attempts)
    if meta["sent_explicit_release"]:
        print("  NOTE: this took a retry, and the retry followed an explicit mouse release "
              "-- if that is what fixed it, the press/release path is the bug")
    session.click_rect(item["rect"])
    time.sleep(0.25)
    current = session.widget(combo_id, "combo")
    if not current or current.get("value") != mode:
        raise ProbeError(f"clicking {mode!r} did not change the combo",
                         {"combo": current, "clicked": item})
    print(f"  value now {current['value']}")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--project", required=True, help="Project name, or a .yaproject path.")
    parser.add_argument("--out", default="/tmp/ya-editor-aa", help="Where the captures go.")
    parser.add_argument("--attempts", type=int, default=3, help="Popup-open attempts per mode.")
    parser.add_argument("--modes", nargs="+", default=["Off", "FXAA", "TAA"])
    parser.add_argument("--pipeline", default="deferred", choices=["deferred", "forward"],
                        help="Strategy to sweep. The probe waits until the UI reports TAA "
                             "available, so a strategy that cannot run it fails here.")
    parser.add_argument("--json", help="Write the whole evidence record here as JSON.")
    args = parser.parse_args()

    try:
        engine = attach(args.project, "editor")
    except SessionError as exc:
        print(str(exc), file=sys.stderr)
        return 2

    out_dir = Path(args.out)
    out_dir.mkdir(parents=True, exist_ok=True)
    session = Session(engine)
    evidence: dict = {"window": None, "widgets": {}, "captures": {}, "diffs": {}, "forward": {}}
    try:
        tab = next((w for w in session.find(text="Render") if w["type"] == "tab"), None)
        if tab is None:
            raise ProbeError("the window has no tab labelled 'Render'")
        print(f"tab: {json.dumps(tab['rect'])}")
        session.click_rect(tab["rect"])
        time.sleep(0.30)
        evidence["widgets"]["tab"] = tab

        combo_id = "RenderAntiAliasing"
        combo = ensure_fully_visible(session, combo_id, window_bottom=768.0)
        if not combo.get("visible"):
            raise ProbeError("the combo never became visible",
                             {"combo": combo, "rows": session.find(id=combo_id)})
        evidence["widgets"]["combo"] = combo
        evidence["window"] = {"logical": [1024, 768], "dpr": 2}

        # Both strategies run all three modes; the flag says which one to sweep so
        # one run proves either. Leaving the previous session's pipeline in place
        # would make "which strategy produced these images" a guess.
        wait_for_taa_available(session, combo_id, args.pipeline)

        for mode in args.modes:
            print(f"{mode}:")
            select_mode(session, combo_id, mode, args.attempts)
            shot = out_dir / f"aa-{mode.lower()}.png"
            result = session.screenshot(shot, "viewport")
            entry = {"path": str(shot), "frame": result.get("frame"),
                     "md5": md5_of(shot) if shot.exists() else None,
                     "bytes": shot.stat().st_size if shot.exists() else None}
            evidence["captures"][mode] = entry
            print(f"  capture {entry}")

        names = list(evidence["captures"])
        for index, left in enumerate(names):
            for right in names[index + 1:]:
                pair = f"{left} vs {right}"
                diff = pixel_diff(Path(evidence["captures"][left]["path"]),
                                  Path(evidence["captures"][right]["path"]))
                evidence["diffs"][pair] = diff
                print(f"{pair}: {json.dumps(diff)}")

        # The end-to-end round trip: the strategy the probe swept is the one the
        # window is running, and TAA is an offer on it. Until R-01 closed, this was
        # the opposite assertion -- Forward refused TAA, so the row was disabled
        # and a click could not land. Both halves are asserted: the row is
        # *enabled*, and clicking it actually changes the combo (a row that looks
        # enabled but is refused downstream would pass an enabled-only check).
        session.call("set_render_pipeline", {"target": args.pipeline})
        time.sleep(3.0)
        before = (session.widget(combo_id, "combo") or {}).get("value")
        item, meta = open_menu(session, combo_id, "TAA", args.attempts)
        after = before
        if item is not None:
            session.click_rect(item["rect"])
            time.sleep(0.25)
            after = (session.widget(combo_id, "combo") or {}).get("value")
        session.key("Escape")
        evidence["forward"] = {"pipeline": args.pipeline, "combo_before": before,
                               "taa_item": item, "combo_after_click": after,
                               "open_attempts": meta["attempts"]}
        print(f"{args.pipeline}: combo={before} taa_enabled={item.get('enabled') if item else None} "
              f"after_click={after}")
        if item is None or not item.get("enabled") or after != "TAA":
            raise ProbeError(f"TAA is not selectable on the {args.pipeline} pipeline",
                             {"combo_before": before, "taa_item": item, "combo_after": after})
        if args.json:
            Path(args.json).write_text(json.dumps(evidence, indent=2), encoding="utf-8")
            print(f"evidence: {args.json}")
        return 0
    except ProbeError as exc:
        print(f"probe failed: {exc}", file=sys.stderr)
        print(json.dumps(exc.diagnostics, indent=2), file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
