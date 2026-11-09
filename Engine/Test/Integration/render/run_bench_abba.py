#!/usr/bin/env python3
"""Interleaved A/B benchmark of the two backends, so machine load cancels out.

A single back-to-back pair measures the machine as much as the backend: with other lines running,
the same build reports 8.3 ms and 14.0 ms for Vulkan within an hour. Alternating the backends
(vulkan, opengl, opengl, vulkan, ...) makes any drift hit both sides equally, and the ratio of the
per-backend medians is the number this reports. Absolute milliseconds are printed too, but they are
only meaningful when the host is quiet.

Usage (under the desktop lock):
    python3 Engine/Test/Integration/render/run_bench_abba.py --bench <cfg> --project <yaproject> --reps 2
"""

from __future__ import annotations

import argparse
import json
import os
import resource
import statistics
import subprocess
import sys
from pathlib import Path

BACKENDS = ("Vulkan", "OpenGL")


def run_once(root: Path, bench: Path, project: str, out: Path, backend: str) -> dict:
    out.mkdir(parents=True, exist_ok=True)
    env = dict(os.environ)
    env["YA_RHI"] = backend
    command = [
        "xmake", "run", "ya-runtime",
        f"--ya-project={project}",
        f"--benchmark={bench}",
        f"--benchmark-output={out}",
        "--log-level=warn",
    ]
    before = resource.getrusage(resource.RUSAGE_CHILDREN)
    completed = subprocess.run(command, cwd=root, env=env, capture_output=True, text=True)
    after = resource.getrusage(resource.RUSAGE_CHILDREN)
    cpu_seconds = ((after.ru_utime - before.ru_utime) + (after.ru_stime - before.ru_stime))
    summary = out / "bench_summary.json"
    if completed.returncode != 0 or not summary.is_file():
        raise RuntimeError(f"{backend}: exit {completed.returncode}, summary {summary.is_file()}"
                           f"\n{completed.stdout[-800:]}\n{completed.stderr[-800:]}")
    data = json.loads(summary.read_text())
    frame = data["frame"]["frameMs"]
    sampled = data["meta"].get("sampledFrames") or 0
    # CPU seconds per frame is immune to machine load in a way wall-clock frame time is not: other
    # processes steal wall time but cannot inflate this process's own user+sys time.
    cpu_ms_per_frame = (1000.0 * cpu_seconds / sampled) if sampled else 0.0
    return {"backend": backend, "mean": frame["mean"], "p50": frame["p50"],
            "p95": frame["p95"], "p99": frame["p99"], "fps": data["frame"]["fps"],
            "cpu_ms_per_frame": cpu_ms_per_frame, "cpu_seconds": cpu_seconds}


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--bench", required=True, type=Path)
    parser.add_argument("--project", required=True)
    parser.add_argument("--reps", type=int, default=2)
    parser.add_argument("--out", required=True, type=Path)
    args = parser.parse_args()

    root = Path(__file__).resolve().parents[4]
    args.out = args.out.resolve()
    order = []
    for repetition in range(args.reps):
        # ABBA: the second half of each repetition runs the other way round, so a monotonic drift
        # over the session lands on both backends instead of on whichever one went second.
        order += list(BACKENDS) if repetition % 2 == 0 else list(reversed(BACKENDS))

    runs = []
    for index, backend in enumerate(order):
        result = run_once(root, args.bench, args.project, args.out / f"run{index}-{backend}", backend)
        runs.append(result)
        print(f"{index}: {backend:7s} mean {result['mean']:7.3f} p50 {result['p50']:7.3f} "
              f"p95 {result['p95']:7.3f} cpu/frame {result['cpu_ms_per_frame']:6.3f} ms", flush=True)

    summary = {}
    for backend in BACKENDS:
        values = [run for run in runs if run["backend"] == backend]
        summary[backend] = {key: statistics.median(run[key] for run in values)
                            for key in ("mean", "p50", "p95", "p99", "fps", "cpu_ms_per_frame")}
    ratio = summary["OpenGL"]["p50"] / summary["Vulkan"]["p50"] if summary["Vulkan"]["p50"] else 0.0
    report = {"bench": str(args.bench), "project": args.project, "runs": runs,
              "median": summary, "gl_over_vk_p50": ratio,
              "gl_over_vk_mean": (summary["OpenGL"]["mean"] / summary["Vulkan"]["mean"]
                                  if summary["Vulkan"]["mean"] else 0.0)}
    (args.out / "abba.json").write_text(json.dumps(report, indent=2) + "\n")

    print()
    cpu_ratio = (summary["OpenGL"]["cpu_ms_per_frame"] / summary["Vulkan"]["cpu_ms_per_frame"]
                 if summary["Vulkan"]["cpu_ms_per_frame"] else 0.0)
    report["gl_over_vk_cpu"] = cpu_ratio
    (args.out / "abba.json").write_text(json.dumps(report, indent=2) + "\n")

    print()
    print(f"{'':8s} {'mean':>8s} {'p50':>8s} {'p95':>8s} {'p99':>8s} {'cpu/frame':>10s}")
    for backend in BACKENDS:
        row = summary[backend]
        print(f"{backend:8s} {row['mean']:8.3f} {row['p50']:8.3f} {row['p95']:8.3f} "
              f"{row['p99']:8.3f} {row['cpu_ms_per_frame']:10.3f}")
    print(f"GL / Vulkan on wall p50: {ratio:.3f}  ({100.0 * (ratio - 1.0):+.1f}%)")
    print(f"GL / Vulkan on CPU time per frame: {cpu_ratio:.3f}  ({100.0 * (cpu_ratio - 1.0):+.1f}%)"
          f"  <- load-insensitive")
    return 0


if __name__ == "__main__":
    sys.exit(main())
