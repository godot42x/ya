#!/usr/bin/env python3
"""Run the editor on a given backend and assert it renders, with no errors.

The editor is the largest consumer of the renderer this repo has: multiple windows, GUI compositing,
the viewport, and whatever the project's scene draws. "The backend works" is not a claim a runtime
crash test can settle, so this gate runs the editor for a bounded number of frames on one backend and
asserts three things:

  the device banner belongs to the requested backend (and the other backend's banner is absent),
  no error lines were logged,
  the capture is not blank.

Requires a desktop session and a build of ya-runtime with the editor (xmake b ya-game-editor).
"""
import argparse
import os
from pathlib import Path
import re
import signal
import subprocess
import sys

BANNERS = {"Vulkan": "Vulkan instance created successfully", "OpenGL": "OpenGLRender: "}
ERROR_MARKERS = ("[Error]", "[ERROR]", "GL_INVALID", "VUID-", "GLD_")


def blank_std(path):
    from PIL import Image
    import numpy as np

    with Image.open(path) as image:
        pixels = np.asarray(image.convert("RGB"))
    return float(pixels.std()), pixels.shape[1], pixels.shape[0]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--backend", choices=sorted(BANNERS), required=True)
    parser.add_argument("--out", required=True, type=Path)
    parser.add_argument("--warmup", type=int, default=120,
                        help="frames before the captured one (default 120)")
    parser.add_argument("--frame", type=int, default=180, help="which frame to capture (default 180)")
    parser.add_argument("--project", default="Example/HelloMaterial/HelloMaterial.yaproject")

    args = parser.parse_args()

    root = Path(__file__).resolve().parents[4]
    out = args.out.resolve()
    out.mkdir(parents=True, exist_ok=True)
    capture = out / f"editor-{args.backend}.png"
    if capture.exists():
        raise SystemExit(f"Refusing stale capture: {capture}; use a new output directory")
    log_path = out / f"editor-{args.backend}.log"

    command = [
        "xmake", "run", "ya-runtime",
        f"--ya-project={args.project}",
        "--editor",
        f"--screenshot={capture}", f"--screenshot-frame={args.frame}",
        f"--screenshot-warmup-frames={args.warmup}", "--screenshot-settle-frames=20",
        "--screenshot-target=viewport",
        # The capture waits for the frame index *and* the warmup, then 20 stable
        # frames: an exit budget of frame + 20 would shut the app down as the
        # screenshot is being requested.
        f"--exit-after-frame={args.frame + args.warmup + 2 * 20 + 60}",
        "--max-lifetime-seconds=300",
        # info, not warn: the device banner this gate asserts on is an INFO line, and a log level
        # that hides it would make the gate assert on nothing.
        "--log-level=info",
    ]
    env = os.environ.copy()
    env["YA_RHI"] = args.backend
    with log_path.open("w", encoding="utf-8") as log:
        process = subprocess.Popen(command, cwd=root, env=env, stdout=log, stderr=subprocess.STDOUT,
                                   start_new_session=os.name != "nt")
        try:
            code = process.wait(timeout=360)
        except subprocess.TimeoutExpired:
            if os.name == "nt":
                subprocess.run(["taskkill", "/F", "/T", "/PID", str(process.pid)], check=False)
            else:
                os.killpg(process.pid, signal.SIGTERM)
            process.wait(timeout=20)
            raise SystemExit(f"editor on {args.backend} timed out; see {log_path}")

    body = re.sub(r"\x1b\[[0-9;]*m", "", log_path.read_text(encoding="utf-8", errors="replace"))
    problems = []
    if code != 0:
        problems.append(f"exit={code}")
    live = [name for name, banner in BANNERS.items() if banner in body]
    if live != [args.backend]:
        problems.append(f"device banner says {live or 'no backend'}, expected [{args.backend}]")
    errors = [line for line in body.splitlines() if any(marker in line for marker in ERROR_MARKERS)]
    if errors:
        problems.append(f"{len(errors)} error line(s), first: {errors[0][:120]}")
    if not capture.is_file():
        problems.append("no capture written")
        std = 0.0
    else:
        std, width, height = blank_std(capture)
        if std < 1.0:
            problems.append(f"capture looks blank (std {std:.2f})")

    if problems:
        print(f"editor on {args.backend}: FAILED -- " + "; ".join(problems))
        return 1
    print(f"editor on {args.backend}: {width}x{height}, std {std:.2f}, {args.frame} frames, no errors")
    return 0


if __name__ == "__main__":
    sys.exit(main())
