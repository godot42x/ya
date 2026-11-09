#!/usr/bin/env python3
"""Keep the editor up on one backend and watch it: the plan asks for ten minutes of that.

A bounded frame-count run proves the editor renders; it says nothing about whether it stays healthy.
This soak launches the editor on a backend, leaves it there for the requested seconds, samples the
process tree's resident memory every 15 s, and then reports:

  the exit code and whether the requested backend was the one that came up,
  every error line the log carries,
  RSS at the start, at the end, and the peak, plus a verdict on growth.

The growth verdict is deliberately crude -- end above start by 25% and 64 MiB fails -- because a soak
that tries to be clever about leak detection lies more than it helps.
"""
import argparse
import json
import os
from pathlib import Path
import re
import signal
import subprocess
import sys
import time

BANNERS = {"Vulkan": "Vulkan instance created successfully", "OpenGL": "OpenGLRender: "}
ERROR_MARKERS = ("[Error]", "[ERROR]", "GL_INVALID", "VUID-", "GLD_")
# The editor spends its first seconds loading the project; judging growth from t=0 measures that.
SETTLE_SECONDS = 60
SAMPLE_SECONDS = 15


def rss_mib():
    total = 0
    listing = subprocess.run(["ps", "-axo", "rss=,command="], capture_output=True, text=True, check=False)
    for line in listing.stdout.splitlines():
        if "ya-runtime" not in line or "grep" in line:
            continue
        head = line.strip().split(None, 1)
        if head and head[0].isdigit():
            total += int(head[0])
    return total / 1024.0


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--backend", choices=sorted(BANNERS), required=True)
    parser.add_argument("--out", required=True, type=Path)
    parser.add_argument("--seconds", type=int, default=600,
                        help="how long to keep the editor up (default 600, the plan criterion)")
    parser.add_argument("--project", default="Example/HelloMaterial/HelloMaterial.yaproject")
    args = parser.parse_args()

    root = Path(__file__).resolve().parents[4]
    out = args.out.resolve()
    out.mkdir(parents=True, exist_ok=True)
    log_path = out / f"soak-{args.backend}.log"
    if log_path.exists():
        raise SystemExit(f"Refusing stale log: {log_path}; use a new output directory")

    command = [
        "xmake", "run", "ya-runtime",
        f"--ya-project={args.project}",
        "--editor",
        f"--max-lifetime-seconds={args.seconds}",
        "--log-level=info",
    ]
    env = os.environ.copy()
    env["YA_RHI"] = args.backend
    samples = []
    started = time.monotonic()
    with log_path.open("w", encoding="utf-8") as log:
        process = subprocess.Popen(command, cwd=root, env=env, stdout=log, stderr=subprocess.STDOUT,
                                   start_new_session=os.name != "nt")
        while True:
            samples.append({"t": round(time.monotonic() - started, 1), "rssMiB": round(rss_mib(), 1)})
            try:
                process.wait(timeout=SAMPLE_SECONDS)
                break
            except subprocess.TimeoutExpired:
                continue
    elapsed = time.monotonic() - started

    body = re.sub(r"\x1b\[[0-9;]*m", "", log_path.read_text(encoding="utf-8", errors="replace"))
    live = [name for name, banner in BANNERS.items() if banner in body]
    errors = [line for line in body.splitlines() if any(marker in line for marker in ERROR_MARKERS)]
    # The first samples are the process arriving: at t=0 the app may not exist yet, and the load
    # peak is the project being read, not a leak. Judge growth from the settled window onward.
    usable = [entry for entry in samples if entry["rssMiB"] > 0.0]
    settled = [entry for entry in usable if entry["t"] >= SETTLE_SECONDS] or usable
    first = settled[0]["rssMiB"] if settled else 0.0
    last = settled[-1]["rssMiB"] if settled else 0.0
    peak = max((entry["rssMiB"] for entry in usable), default=0.0)

    problems = []
    if process.returncode != 0:
        problems.append(f"exit={process.returncode}")
    if live != [args.backend]:
        problems.append(f"device banner says {live or 'no backend'}, expected [{args.backend}]")
    if errors:
        problems.append(f"{len(errors)} error line(s), first: {errors[0][:120]}")
    # A smell test, not leak detection: a project cache legitimately grows. What must not happen is
    # the settled footprint running away -- 25% plus 64 MiB is the line this gate draws.
    if settled and last > first * 1.25 + 64.0:
        problems.append(f"RSS grew from {first:.0f} to {last:.0f} MiB after the {SETTLE_SECONDS} s settle window")

    report = {
        "backend": args.backend,
        "requestedSeconds": args.seconds,
        "elapsedSeconds": round(elapsed, 1),
        "exitCode": process.returncode,
        "liveBackends": live,
        "errorLines": len(errors),
        "rss": {"settledMiB": first, "lastMiB": last, "peakMiB": peak, "settleSeconds": SETTLE_SECONDS,
                "samples": samples},
        "problems": problems,
    }
    (out / f"soak-{args.backend}.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")

    if problems:
        print(f"editor soak on {args.backend}: FAILED -- " + "; ".join(problems))
        return 1
    print(f"editor soak on {args.backend}: {elapsed:.0f} s, {len(usable)} samples, RSS after the "
          f"{SETTLE_SECONDS} s settle {first:.0f} -> {last:.0f} MiB (peak {peak:.0f}), no errors")
    return 0


if __name__ == "__main__":
    sys.exit(main())
