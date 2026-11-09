#!/usr/bin/env python3
"""Isolated sprite2d regression: build, run the game runtime, then run the checks.

Runs the game runtime (not the editor: the runtime's displayed view publishes its
images as soon as it renders, while the editor viewport additionally needs a laid-out
tab). The instance lifecycle is the shared one (Script/ya_tools/control).
"""

import argparse
import subprocess
import sys
from pathlib import Path

from ya_tools.paths import SCRIPT_DIR, REPO_ROOT as ROOT

from ya_tools.control import instance_exit_status, start, tail_log  # noqa: E402


def main() -> int:
    parser = argparse.ArgumentParser(description="Run isolated sprite2d regression smoke")
    parser.add_argument("--port", type=int, help="Automation control port; default picks a free one.")
    parser.add_argument("--project", default="Example/HelloMaterial/HelloMaterial.yaproject")
    parser.add_argument("--screenshot", default="Engine/Saved/Automation/Sprite2DRegression")
    parser.add_argument("--skip-build", action="store_true")
    parser.add_argument("--timeout", type=int, default=120)
    args = parser.parse_args()

    project = Path(args.project)
    project = project if project.is_absolute() else ROOT / project

    if not args.skip_build:
        built = subprocess.run([str(ROOT / "ya"), "build", str(project)], cwd=str(ROOT))
        if built.returncode != 0:
            return built.returncode

    try:
        session = start(project, "game", port=args.port,
                        lifetime=args.timeout + 300.0,
                        startup_timeout=float(args.timeout))
    # Both SessionError and the build package's TargetQueryError are RuntimeErrors:
    # an unresolvable launch is the caller's answer, not a traceback.
    except RuntimeError as exc:
        print(str(exc), file=sys.stderr)
        return 1

    checked = None
    try:
        for note in session.notes:
            print(note)
        checked = subprocess.run(
            [sys.executable, str(Path(__file__).with_name("test_sprite2d_isolated.py")),
             "--port", str(session.port), "--screenshot", args.screenshot],
            cwd=str(ROOT),
        )
    finally:
        for note in session.close():
            print(note)

    if checked.returncode != 0:
        print(tail_log(session.log_path), file=sys.stderr)
        return checked.returncode
    # The instance is ours: its exit is part of the result. A teardown we had to signal,
    # or a non-zero code, is not a clean pass even when every assertion above held.
    ended_cleanly, detail = instance_exit_status(session)
    if not ended_cleanly:
        print(detail, file=sys.stderr)
        print(tail_log(session.log_path), file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
