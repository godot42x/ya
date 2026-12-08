#!/usr/bin/env python3
"""Every backend must shut down cleanly, on both ends.

Why this exists: HelloMaterial on Vulkan aborted on roughly one run in ten while EXITING. The
cause was teardown order, not rendering -- queued offscreen jobs still held their render
targets, the queue outlived the device, and releasing those images called into a destroyed
backend (an abort inside the driver, or an uncaught `mutex lock failed` out of a destructor).
Nothing caught it: every frame was correct, the exit code was the only symptom, and it only
happened on the backend the run happened to use.

The check runs a scene for a few frames per backend and judges the shade of the shutdown the
process reports: a non-zero exit, an uncaught exception, a fatal signal, or a backend that
says it released resources after the device went away. All four mean the same thing -- some
owner shipped its resources past the frame -- and the message names the resource.

Needs a built runtime and a display, so it is an audit row (`./ya ci`) and not a per-commit
one. No build means exit 2 (environment), never a finding.

Usage: uv run --python 3.12 python -m ya_tools.checks.check_runtime_teardown
                                                     [--runs N] [--self-test]
"""

from __future__ import annotations

import argparse
import subprocess
import sys
from pathlib import Path

from ya_tools import launch  # the one place this tooling records a child process
from ya_tools.paths import REPO_ROOT

REPO = REPO_ROOT

#: One scene is enough: the defect is in the shutdown path, not in what was drawn. HelloMaterial
#: is the scene the abort was measured on, and it exercises the 3D path both backends share.
SCENE = REPO / "Example/HelloMaterial/HelloMaterial.yaproject"

#: What a shutdown must never say. Each phrase is a different backend's way of reporting the
#: same fact, so a rule per message keeps one backend from passing on the other's wording.
FORBIDDEN = (
    "uncaught exception",
    "fatal signal",
    "teardown released",
    "destroyed after the device",
    "still owned when the allocator",
    "Invalid device",
)

#: A frame or two lands inside the window the defect needed; more frames only cost time.
DEFAULT_RUNS = 3
DEFAULT_FRAMES = 2


def find_runtime() -> Path | None:
    """The newest built runtime, whatever mode built it."""
    built = [path for pattern in ("ya-runtime", "ya-runtime.exe")
             for path in REPO.glob(f"build/*/*/*/{pattern}") if path.is_file()]
    if not built:
        return None
    return max(built, key=lambda path: path.stat().st_mtime)


def judge(returncode: int, output: str) -> list[str]:
    """What is wrong with this run, in the words the run itself used."""
    problems: list[str] = []
    if returncode != 0:
        problems.append(f"exit={returncode}")
    for phrase in FORBIDDEN:
        if phrase in output:
            problems.append(phrase)
    return problems


def run_once(runtime: Path, backend: str, frames: int) -> tuple[int, str]:
    completed = launch.probe(
        [str(runtime), f"--ya-project={SCENE}", f"--exit-after-frame={frames}",
         f"--render-api={backend}", "--log-level", "info"],
        cwd=REPO,
        timeout=180,
    )
    return completed.returncode, completed.stdout + completed.stderr


def self_test() -> int:
    """The checker must go red on the reports the defect actually produced."""
    cases = (
        (0, "[Info] frame 3 done", []),
        (134, "", ["exit=134"]),
        (0, "=== uncaught exception: mutex lock failed: Invalid argument ===",
         ["uncaught exception"]),
        (0, "[Warn] [Vulkan] teardown released 3 image(s) that outlived the frame: CubeMap_SkyboxCubemap",
         ["teardown released"]),
        (0, "[Error] [Vulkan] image 'X' destroyed after the device", ["destroyed after the device"]),
        (0, "Vulkan teardown: 3 allocation(s) over 1 bytes are still owned when the allocator is destroyed",
         ["still owned when the allocator"]),
    )
    failed = 0
    for returncode, output, expected in cases:
        actual = judge(returncode, output)
        if actual != expected:
            failed += 1
            print(f"self-test: {output[:60]!r} -> {actual}, expected {expected}")
    print(f"self-test: {len(cases) - failed}/{len(cases)} cases judged as expected")
    return 1 if failed else 0


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--runs", type=int, default=DEFAULT_RUNS)
    parser.add_argument("--frames", type=int, default=DEFAULT_FRAMES)
    parser.add_argument("--self-test", action="store_true")
    parser.add_argument("--backend", action="append", choices=("vulkan", "opengl"))
    arguments = parser.parse_args()

    if arguments.self_test:
        return self_test()

    runtime = find_runtime()
    if runtime is None:
        print("runtime-teardown: no built ya-runtime; run ./ya b ya-runtime first")
        return 2
    if not SCENE.is_file():
        print(f"runtime-teardown: scene missing: {SCENE.relative_to(REPO)}")
        return 2

    backends = arguments.backend or ["vulkan", "opengl"]
    failed = 0
    print(f"runtime-teardown: {runtime.relative_to(REPO)}, {arguments.runs} run(s) per backend")
    for backend in backends:
        problems: list[str] = []
        for index in range(1, arguments.runs + 1):
            try:
                returncode, output = run_once(runtime, backend, arguments.frames)
            except subprocess.TimeoutExpired:
                problems.append(f"run {index}: timed out")
                continue
            found = judge(returncode, output)
            if found:
                problems.append(f"run {index}: {', '.join(found)}")
        if problems:
            failed += 1
            print(f"  {backend}: FAILED")
            for problem in problems:
                print(f"    {problem}")
        else:
            print(f"  {backend}: {arguments.runs}/{arguments.runs} clean")

    if failed:
        print("runtime-teardown: a backend shipped resources past the device; the message names it")
        return 1
    print("runtime-teardown: both backends exited clean")
    return 0


if __name__ == "__main__":
    sys.exit(main())
