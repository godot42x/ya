#!/usr/bin/env python3
"""One-shot diagnosis: open a .yaui in the designer and enter Play, capturing
screenshots after each step. Diagnostic harness for the designer-preview and
play-viewport issues; not a gated smoke.

The editor instance and the connection come from the shared control plane
(Script/ya_tools/control); this file only holds the diagnosis step list.
"""

import argparse
import json
import sys
import time
from pathlib import Path

from ya_tools.paths import SCRIPT_DIR, REPO_ROOT as ROOT

from ya_tools.control import RpcClient, instance_exit_status, start, tail_log  # noqa: E402


def require_ok(result: dict, label: str) -> dict:
    if not result.get("ok"):
        raise RuntimeError(f"{label} failed: {result.get('error')}")
    return result.get("result", {})


def main() -> int:
    parser = argparse.ArgumentParser(description="Designer preview + play diagnosis")
    parser.add_argument("--port", type=int, help="Automation control port; default picks a free one.")
    parser.add_argument("--project", default="Example/2DRpgPrototype/2DRpgPrototype.yaproject")
    parser.add_argument("--ui-doc", default="ProjectContent://UI/Dialogue.yaui.json")
    parser.add_argument("--startup-timeout", type=int, default=180)
    parser.add_argument("--no-project-open", action="store_true")
    parser.add_argument("--skip-designer", action="store_true")
    parser.add_argument("--window-width", type=int, default=0)
    parser.add_argument("--window-height", type=int, default=0)
    parser.add_argument("--out-dir", default="Engine/Saved/Automation/diag")
    args = parser.parse_args()

    project = Path(args.project)
    project = project if project.is_absolute() else ROOT / project
    out_dir = Path(args.out_dir)
    out_dir = out_dir if out_dir.is_absolute() else ROOT / out_dir
    out_dir.mkdir(parents=True, exist_ok=True)

    engine_args = []
    if args.window_width > 0 and args.window_height > 0:
        engine_args += [f"--width={args.window_width}", f"--height={args.window_height}"]

    try:
        session = start(project, "editor", port=args.port,
                        lifetime=float(args.startup_timeout + 600),
                        startup_timeout=float(args.startup_timeout),
                        engine_args=tuple(engine_args))
    # Both SessionError and the build package's TargetQueryError are RuntimeErrors:
    # an unresolvable launch is the caller's answer, not a traceback.
    except RuntimeError as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return 1

    for note in session.notes:
        print(note)

    client = RpcClient(session.port)
    checked = 0
    try:
        time.sleep(3.0)  # let the editor window finish building
        # A CLI --project launch skips the browser phase entirely
        # (EditorLaunchFlow::begin goes straight to Editor), so there is no
        # browser session to route project.open through.
        if not args.no_project_open:
            print("project.open:", json.dumps(client.command("project.open", {"path": str(project)})))
            time.sleep(6.0)  # splash -> editor main window

        if not args.skip_designer:
            print("ui_designer.open:",
                  json.dumps(client.command("ui_designer.open", {"path": args.ui_doc})))
            time.sleep(3.0)

        for label, target, name in (("designer", "presentation", "designer.png"),
                                    ("pre-play viewport", "viewport", "baseline-viewport.png"),
                                    ("play", "presentation", "play.png"),
                                    ("play viewport", "viewport", "play-viewport.png")):
            if label == "play":
                print("runtime.play:", json.dumps(client.command("runtime.play")))
                time.sleep(6.0)
            shot = require_ok(client.request("capture_screenshot",
                                             {"target": target, "path": str(out_dir / name)}),
                              f"capture {label}")
            print(f"{label} shot:", shot.get("path"))

        print("runtime.stop:", json.dumps(client.command("runtime.stop")))
        time.sleep(2.0)
    except Exception as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        checked = 1
    finally:
        for note in session.close():
            print(note)

    if checked != 0:
        return checked
    # The instance is ours: its exit is part of the result. A teardown we had to signal,
    # or a non-zero code, is not a clean pass even when every step above held.
    ended_cleanly, detail = instance_exit_status(session)
    if not ended_cleanly:
        print(detail, file=sys.stderr)
        print(tail_log(session.log_path), file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
