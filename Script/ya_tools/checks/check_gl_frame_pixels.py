#!/usr/bin/env python3
"""The GL runtime draws a frame, and the capture of it says a scene was drawn.

Why this exists: the GL backend once produced frames nobody measured -- a capture that came back
uniform, transparent, or a solid clear colour was described as "a frame was produced" by the four
corner samples that lane used, and a pixel regression stayed invisible until someone looked at a
picture by hand.

This row takes the two halves the lane already has and makes them one gate: it captures a real
frame from the packaged HelloMaterial scene on GL, then hands the PNG to the frame assertion,
which measures the frame's own colour regions and refuses a capture that is not a composed scene.
The assertion is also run on synthetic frames (`--self-test`), so a check that stopped rejecting
blank captures is caught by the other row rather than by silence.

Needs a built GL runtime and a display, so it is an audit row (`./ya ci`) and not a per-commit one.
No build means exit 2 (environment), never a finding.

Usage: uv run --python 3.12 python -m ya_tools.checks.check_gl_frame_pixels
                                                    [--keep DIR] [--self-test]
"""

from __future__ import annotations

import argparse
import sys
import tempfile
from pathlib import Path

from ya_tools import launch  # the one place this tooling records a child process
from ya_tools.paths import REPO_ROOT

REPO = REPO_ROOT

#: The packaged scene the lane measures on: it exercises the 3D path and the material bindings.
SCENE = REPO / "Example/HelloMaterial/HelloMaterial.yaproject"

#: The assertion that reads the PNG. It lives next to the soak and the shot tools because it is
#: about frames, not about the lint gate's own plumbing.
VERIFIER = REPO / "Engine/Test/Integration/render/verify_gl_frame_pixels.py"

#: Enough frames for the driver to have uploaded what it needs, few enough to stay a quick row.
CAPTURE_FRAMES = 20


def find_runtime() -> Path | None:
    """The newest built runtime, whatever mode built it."""
    built = [path for path in REPO.glob("build/*/*/*/ya-runtime") if path.is_file()]
    if not built:
        return None
    return max(built, key=lambda path: path.stat().st_mtime)


def capture(runtime: Path, out_dir: Path) -> tuple[Path | None, str]:
    """Run the runtime until it writes the frame; returns the PNG and what the run said."""
    png = out_dir / "gl-frame.png"
    command = [
        str(runtime),
        f"--ya-project={SCENE}",
        "--render-api=opengl",
        "--width=640",
        "--height=400",
        "--max-lifetime-seconds=40",
        "--log-level=info",
        f"--screenshot={png}",
        f"--screenshot-frame={CAPTURE_FRAMES}",
        "--screenshot-warmup-frames=10",
        "--screenshot-settle-frames=10",
        "--screenshot-target=presentation",
    ]
    completed = launch.probe(command, timeout=180)
    if completed.returncode != 0:
        tail = (completed.stderr or completed.stdout or "").strip().splitlines()[-4:]
        return None, f"the capture run exited {completed.returncode}: " + " | ".join(tail)
    if not png.is_file():
        return None, f"the capture run exited 0 but wrote no frame at {png}"
    return png, ""


def verify(png: Path) -> tuple[bool, str]:
    """Ask the frame assertion; its report is the finding when it refuses."""
    completed = launch.probe([sys.executable, str(VERIFIER), "--image", str(png)], timeout=120)
    report = (completed.stdout or "").strip().splitlines()
    if completed.returncode == 0:
        return True, report[-1] if report else ""
    failing = [line for line in report if line.startswith("FAIL")]
    return False, " ; ".join(failing) if failing else (completed.stderr or "").strip()[-300:]


def self_test() -> int:
    """The assertion must still refuse the captures this row exists to catch."""
    completed = launch.probe([sys.executable, str(VERIFIER), "--self-test"], timeout=120)
    report = (completed.stdout or "").strip().splitlines()
    if completed.returncode == 0:
        print("the frame assertion still rejects flat, transparent, two-tone and noise captures")
        return 0
    print("the frame assertion accepts a synthetic frame it should refuse:")
    for line in report:
        print(f"  {line}")
    return 1


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--keep", type=Path, help="write the captured frame here instead of a temp dir")
    parser.add_argument("--self-test", action="store_true")
    args = parser.parse_args()
    if args.self_test:
        return self_test()

    runtime = find_runtime()
    if runtime is None:
        print("no built runtime; run `./ya b ya-runtime` first")
        return 2

    out_dir = args.keep or Path(tempfile.mkdtemp(prefix="gl-frame-"))
    out_dir.mkdir(parents=True, exist_ok=True)
    png, problem = capture(runtime, out_dir)
    if png is None:
        print(f"FAIL {problem}")
        return 1

    accepted, finding = verify(png)
    if not accepted:
        print(f"FAIL the captured frame does not describe a drawn scene: {finding}")
        print(f"the frame is kept at {png}")
        return 1
    print(f"the GL runtime drew the scene, and the frame says so: {finding}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
