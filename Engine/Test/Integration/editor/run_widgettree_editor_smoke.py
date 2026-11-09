#!/usr/bin/env python3
"""Run a bounded WidgetTree editor smoke.

The instance is started and owned through the shared control plane
(Script/ya_tools/control): readiness is the record of the process this runner started,
and cleanup ends only that process. Building stays the ./ya build entry's job.
"""

import argparse
import subprocess
import sys
from pathlib import Path

from ya_tools.paths import SCRIPT_DIR, REPO_ROOT as ROOT

from ya_tools.control import instance_exit_status, start, tail_log  # noqa: E402


def main() -> int:
    parser = argparse.ArgumentParser(description="Run a bounded WidgetTree editor smoke")
    parser.add_argument("--port", type=int, help="Automation control port; default picks a free one.")
    parser.add_argument("--project", default="Example/HelloMaterial/HelloMaterial.yaproject")
    parser.add_argument("--skip-build", action="store_true")
    parser.add_argument("--startup-timeout", type=int, default=120)
    parser.add_argument("--frame-budget", type=int, default=240)
    parser.add_argument("--min-frame-delta", type=int, default=30)
    parser.add_argument("--perf-window", type=float, default=0.0,
                        help="seconds per steady-state window; 0 keeps the smoke functional only")
    parser.add_argument("--min-fps", type=float, default=25.0)
    parser.add_argument("--pie", action="store_true", help="gate the steady state while the game runs too")
    parser.add_argument("--presentation-shot",
                        default="Engine/Saved/Automation/widgettree-editor-smoke-presentation.png")
    args = parser.parse_args()

    project = Path(args.project)
    project = project if project.is_absolute() else ROOT / project

    if not args.skip_build:
        built = subprocess.run([str(ROOT / "ya"), "build", str(project), "--editor"], cwd=str(ROOT))
        if built.returncode != 0:
            return built.returncode

    # A perf window needs the process to stay up; the frame budget otherwise bounds it.
    engine_args = ["--editor-chrome=widgettree"]
    if args.perf_window <= 0.0:
        engine_args.append(f"--exit-after-frame={args.frame_budget}")

    try:
        session = start(project, "editor", port=args.port,
                        lifetime=float(args.startup_timeout + 600),
                        startup_timeout=float(args.startup_timeout),
                        engine_args=tuple(engine_args))
    # Both SessionError and the build package's TargetQueryError are RuntimeErrors:
    # an unresolvable launch is the caller's answer, not a traceback.
    except RuntimeError as exc:
        print(str(exc), file=sys.stderr)
        return 1

    for note in session.notes:
        print(note)

    try:
        checked = subprocess.run(
            [sys.executable, str(Path(__file__).with_name("test_widgettree_editor_smoke.py")),
             "--port", str(session.port),
             "--presentation-shot", args.presentation_shot,
             "--min-frame-delta", str(args.min_frame_delta),
             "--timeout", str(args.startup_timeout),
             "--engine-log", str(session.log_path),
             "--perf-window", str(args.perf_window),
             "--min-fps", str(args.min_fps),
             *(["--pie"] if args.pie else [])],
            cwd=str(ROOT),
        )
    finally:
        notes = session.close()

    for note in notes:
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
    try:
        raise SystemExit(main())
    except Exception as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        raise
