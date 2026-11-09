#!/usr/bin/env python3
"""Boot the runtime on one backend for N frames and refuse a broken startup chain.

Why this exists: the windowed Vulkan variants are SKIPPED on this machine (21 of the 42 windowed tests), so
nothing in the suite ever starts the runtime on Vulkan. `App_PBR_BRDF_LUT` then trapped the recorder on a stale
layout transition, and behind it sat two descriptor-write validation errors -- both invisible to every gate we
had, and both of the class "the frame never gets recorded". A failure there is not a pixel difference to be
compared; it is a chain that stops, which is what an exit code plus a named log line can answer in fifteen
seconds.

Verdict, in order of what it proves:

  exit code != 0                          -> RED (the process stopped; the log tail is printed)
  log has "Tracked image layout mismatch" -> RED (the recorder refused an explicit transition)
  log has "VUID-"                         -> RED (a validation error reached the driver)
  log has "[Error]"                       -> RED (the engine reported one)
  otherwise                               -> GREEN

A missing binary or project is NOT a red run: it is a checkout that has not been built, which is a different
answer and must not be reported as a regression (environment not ready / stale data / real regression are three
classes, and this keeps them apart).

--self-test feeds canned (exit code, log) pairs through the SAME classifier and requires every verdict below. A
gate nobody has ever seen fail is a gate nobody knows works, and this one is cheap to prove.

Usage:
    uv run --python 3.12 python Engine/Test/Integration/render/smoke_runtime.py --backend vulkan --frames 30
    uv run --python 3.12 python Engine/Test/Integration/render/smoke_runtime.py --self-test

Windowed, so wrap it in the desktop lock:
    uv run --python 3.12 python Script/agent/ya_lock.py --kind desktop run -- \
        uv run --python 3.12 python Engine/Test/Integration/render/smoke_runtime.py --backend opengl
"""
import argparse
import os
from pathlib import Path
import re
import signal
import subprocess
import sys
import time

# The artifact comes from the configured build graph, not from a scan of build/: "the newest
# ya-runtime under build/" answers yesterday's question (another lane, another mode).
_SCRIPT_DIR = Path(__file__).resolve().parents[4] / "Script"
if str(_SCRIPT_DIR) not in sys.path:
    sys.path.insert(0, str(_SCRIPT_DIR))

from ya_tools.build import lease, targets  # noqa: E402  (after sys.path: a script, not a package)

EXIT_ENVIRONMENT = 2
EXIT_RED = 1
EXIT_GREEN = 0

RED_MARKERS = (
    ("Tracked image layout mismatch", "the recorder refused an explicit layout transition"),
    ("VUID-", "a Vulkan validation error reached the driver"),
    ("[Error]", "the engine reported an error"),
)

# Not a regression, and not this tree's business: the engine refuses to start when another process already holds
# this project's instance lock (AppKernel reports it as "already running as pid N"). Every one of those lines is the
# machine's state, so it gets its own verdict instead of teaching people to ignore a red gate.
CONFLICT_MARKERS = (
    ("already running as pid", "the project's instance lock is held by another engine"),
)

ANSI = re.compile(r"\x1b\[[0-9;]*m")


def classify(exit_code, log_text):
    """GREEN, RED or BLOCKED plus the reason. The ONE place a verdict is decided, so --self-test proves this function.

    BLOCKED is the third class the project's gate doctrine asks for (environment not ready / stale data / real
    regression): the engine refuses to start when another instance already holds this project's lock, which is a
    property of the machine, not of the tree. Reporting that as RED taught everyone to ignore this gate -- three
    runs in one afternoon were red for it while the binary was fine.
    """
    body = ANSI.sub("", log_text)
    for marker, reason in CONFLICT_MARKERS:
        hits = [line for line in body.splitlines() if marker in line]
        if hits:
            return "BLOCKED", f"another engine instance holds this project's lock: {hits[0].strip()[:160]}"
    if exit_code != 0:
        return "RED", f"exit code {exit_code} (the process stopped; a boot chain that stops is the evidence)"
    for marker, reason in RED_MARKERS:
        hits = [line for line in body.splitlines() if marker in line]
        if hits:
            return "RED", f"{len(hits)} line(s) with {marker!r}: {reason}\n    first: {hits[0].strip()[:160]}"
    return "GREEN", "exit 0 and no failure marker"


def runtime_binary(override, mode):
    """(binary, problem): the configured ya-runtime, or the explicit path, or why neither works.

    mode is a CHECK, not a directory to search: the checkout is configured for one mode, and a
    request for another is an environment fact to state -- never a reason to run whichever binary
    happens to carry that name in its path.
    """
    try:
        binary = targets.artifact("ya-runtime", override=override)
    except targets.TargetQueryError as error:
        return None, str(error)
    if mode and binary.parent.name != mode:
        return None, (f"this checkout is configured for {binary.parent.name} (artifact {binary}), "
                      f"not the {mode} you asked for: run ./ya cfg --mode {mode}")
    return str(binary), ""


def run_backend(root, backend, project, frames, binary, seconds, log_level):
    if binary is None or not Path(binary).is_file():
        return (EXIT_ENVIRONMENT,
                f"no runtime binary at {binary!r}; build it first (Script/agent/ya_build.py ya-runtime)",
                "")
    if not (root / project).exists():
        return EXIT_ENVIRONMENT, f"no project at {project}", ""

    # Frame-bounded with a wall-clock backstop: a run that never reaches its frame budget has to end with an exit
    # code, not with a hung gate.
    command = [
        str(binary),
        f"--ya-project={project}",
        f"--exit-after-frame={frames}",
        "--width=960",
        "--height=640",
        f"--max-lifetime-seconds={seconds}",
        f"--log-level={log_level}",
        # Nobody is watching this run: it must not take focus and must not cover the screen. The engine
        # already defaults to not-focusable for --screenshot/--automation-config runs, but the smoke passes
        # neither, so before this flag its window popped up centred and stole focus from whoever was typing.
        "--no-focus",
    ]
    environment = os.environ.copy()
    environment["YA_RHI"] = backend
    started = time.monotonic()
    # A READER of the built binary: this must not overlap a configure or a build of the same
    # checkout, which is exactly what a shared lease excludes (writers) without excluding
    # another reader.
    with lease.reading("smoke " + backend, checkout=root):
        process = subprocess.Popen(command, cwd=root, env=environment, stdout=subprocess.PIPE,
                                  stderr=subprocess.STDOUT, text=True,
                                  start_new_session=os.name != "nt")
        try:
            output = process.communicate(timeout=seconds + 30)[0] or ""
        except subprocess.TimeoutExpired:
            if os.name == "nt":
                process.kill()
            else:
                os.killpg(process.pid, signal.SIGTERM)
            output = process.communicate(timeout=10)[0] or ""
            return (EXIT_RED, f"no exit within {seconds + 30}s (the run never reached its frame"
                    f" budget)", output)
    duration = round(time.monotonic() - started, 1)
    note = f"ran {duration}s: {backend} " + " ".join(command[1:])
    return process.returncode, note, output


def self_test():
    """The classifier against canned observations: every case names what it must prove."""
    cases = [
        ("clean run", 0, "[Info] draw census: recorded 9 issued 9 refused 0\n", "GREEN"),
        ("process stopped", 133, "", "RED"),
        ("layout mismatch", 0, "[Error] Tracked image layout mismatch before explicit transition on image 1\n", "RED"),
        ("validation error", 0, "Validation Error: [ VUID-VkWriteDescriptorSet-dstArrayElement-00321 ]\n", "RED"),
        ("engine error", 0, "[Error] Sprite2D: the device refused resource descriptor pool #0\n", "RED"),
        ("instance lock held", 1,
         "[Error] Refusing to start 'p|game': already running as pid 4242 (automation control port 53750).\n",
         "BLOCKED"),
    ]
    print("self-test: the same classifier, canned observations")
    failures = 0
    for name, exit_code, log, want in cases:
        got, reason = classify(exit_code, log)
        ok = got == want
        failures += 0 if ok else 1
        label = "ok" if ok else "FAIL"
        print(f"  [{label}] {name}: expected {want}, got {got} -- {reason}")
    if failures:
        print(f"self-test: {failures} case(s) disagreed with the classifier")
        return EXIT_RED
    print(f"self-test: {len(cases)}/{len(cases)} cases agree; the gate has been seen green, red and blocked")
    return EXIT_GREEN


def main():
    root = Path(__file__).resolve().parents[4]
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--backend", choices=["vulkan", "opengl"])
    parser.add_argument("--project", default="Example/HelloMaterial/HelloMaterial.yaproject")
    parser.add_argument("--frames", type=int, default=30, help="frames the run must reach before it exits")
    parser.add_argument("--seconds", type=int, default=40, help="wall-clock budget handed to the runtime")
    parser.add_argument("--mode", default=None,
                        help="assert the checkout is configured for this mode (default: accept what ./ya cfg set)")
    parser.add_argument("--binary", default=None,
                        help="explicit ya-runtime path; overrides the configured artifact for this run")
    parser.add_argument("--log-level", default="warn")
    parser.add_argument("--self-test", action="store_true", help="prove the classifier goes green AND red")
    args = parser.parse_args()

    if args.self_test:
        return self_test()
    if not args.backend:
        parser.error("--backend is required unless --self-test")

    binary, problem = runtime_binary(args.binary, args.mode)
    if problem:
        print(f"ENVIRONMENT NOT READY: {problem}")
        return EXIT_ENVIRONMENT
    exit_code, note, log = run_backend(root, args.backend, args.project, args.frames, binary, args.seconds,
                                       args.log_level)
    if exit_code == EXIT_ENVIRONMENT:
        print(f"ENVIRONMENT NOT READY: {note}")
        return EXIT_ENVIRONMENT

    verdict, reason = classify(exit_code, log)
    if verdict == "BLOCKED":
        # Environment, not a regression: exit code 2 keeps it out of a red gate while still failing a caller that
        # demanded an answer (silence would let a permanently blocked machine look green).
        print(f"SMOKE {args.backend}: BLOCKED -- {reason}")
        print(f"  {note}")
        return EXIT_ENVIRONMENT
    print(f"SMOKE {args.backend}: {verdict} -- {reason}")
    print(f"  {note}")
    if verdict != "GREEN":
        print("  log tail:")
        for line in ANSI.sub("", log).splitlines()[-12:]:
            print(f"    {line[:200]}")
        return EXIT_RED
    return EXIT_GREEN


if __name__ == "__main__":
    sys.exit(main())
