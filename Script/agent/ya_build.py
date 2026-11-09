#!/usr/bin/env python3
"""Machine-aware build entry point.

Three agents each owning a worktree build is fine for caching and terrible for one
laptop: two 5 GB link steps plus six compilers is how the machine ends up swapping.
This wrapper takes a machine-wide slot (default 2) and picks -j from free memory, so
N agents queue instead of fighting.

    Script/agent/ya_build.py ya-render-3d-test
    YA_BUILD_JOBS=4 Script/agent/ya_build.py ya-game-editor
    Script/agent/ya_lock.py --kind machine status

Environment:
  YA_BUILD_JOBS         override the computed -j
  YA_BUILD_SLOTS        machine-wide slots (default 2)
  YA_BUILD_LINKJOBS     parallel link jobs (default 1: link steps are the memory spike)
  YA_BUILD_MAX_LOAD     wait while the load average is at or above this (default 8)
  YA_BUILD_MIN_FREE_GB  wait while free memory is below this (default 2)
  YA_BUILD_MAX_WAIT     give up waiting after this many seconds (default 1800)
"""

from __future__ import annotations

import os
import subprocess
import sys
import time
from pathlib import Path

SCRIPT_DIR = Path(__file__).resolve().parent
LOCK = SCRIPT_DIR / "ya_lock.py"


def free_gb() -> int:
    """Free memory in whole GB, counting the pages the OS would reclaim."""
    if sys.platform == "darwin":
        page = int(subprocess.run(["sysctl", "-n", "hw.pagesize"], capture_output=True,
                                  text=True).stdout.strip() or 4096)
        try:
            out = subprocess.run(["vm_stat"], capture_output=True, text=True).stdout
        except OSError:
            return 8
        free = inactive = 0
        for line in out.splitlines():
            if line.startswith("Pages free:"):
                free = int(line.split(":")[1].strip().rstrip("."))
            elif line.startswith("Pages inactive:"):
                inactive = int(line.split(":")[1].strip().rstrip("."))
        return (free + inactive) * page // 1024 // 1024 // 1024
    try:
        with open("/proc/meminfo", encoding="utf-8") as handle:
            for line in handle:
                if line.startswith("MemAvailable:"):
                    return int(line.split()[1]) // 1024 // 1024
    except OSError:
        pass
    return 8


def load_average() -> int:
    if sys.platform == "darwin":
        out = subprocess.run(["sysctl", "-n", "vm.loadavg"], capture_output=True, text=True).stdout
        return int(float(out.replace("{", " ").replace("}", " ").split()[0]))
    try:
        return int(float(Path("/proc/loadavg").read_text().split()[0]))
    except (OSError, ValueError, IndexError):
        return 0


def wait_for_headroom() -> None:
    """A slot only helps once the machine is healthy enough to run a compiler.

    With three agents already mid-build the load average can sit above 20; starting one
    more job then just moves the thrash around, so wait for the storm to pass first.
    """
    limit = int(os.environ.get("YA_BUILD_MAX_LOAD", "8"))
    headroom = int(os.environ.get("YA_BUILD_MIN_FREE_GB", "2"))
    max_wait = int(os.environ.get("YA_BUILD_MAX_WAIT", "1800"))
    waited = 0
    while True:
        load = load_average()
        gb = free_gb()
        if load < limit and gb >= headroom:
            return
        if waited % 60 == 0:
            print(f"[ya_build] waiting for headroom: load {load} (limit {limit}), "
                  f"free {gb} GB (need {headroom})", file=sys.stderr)
        if waited >= max_wait:
            print(f"[ya_build] giving up waiting for headroom after {waited}s; building anyway",
                  file=sys.stderr)
            return
        time.sleep(10)
        waited += 10


def main(argv: list[str]) -> int:
    if not argv:
        print("usage: ya_build.py <xmake build args...>   e.g. ya-render-3d-test", file=sys.stderr)
        return 64

    budget = os.environ.get("YA_BUILD_JOBS", "")
    if budget:
        jobs = int(budget)
        gb = free_gb()
    else:
        gb = free_gb()
        # One job per ~3 GB of headroom keeps a two-slot machine under its memory
        # ceiling; the floor of 1 means a starved machine still progresses.
        jobs = max(1, min(6, gb // 3))

    linkjobs = os.environ.get("YA_BUILD_LINKJOBS", "1")
    slots = os.environ.get("YA_BUILD_SLOTS", "2")

    wait_for_headroom()
    print(f"[ya_build] free {gb} GB -> -j{jobs} --linkjobs={linkjobs}, {slots} machine slot(s)",
          file=sys.stderr)

    env = os.environ.copy()
    env["YA_MACHINE_BUILD_SLOTS"] = slots
    command = [sys.executable, str(LOCK), "--kind", "machine", "run", "--",
               "xmake", "b", f"-j{jobs}", f"--linkjobs={linkjobs}", *argv]
    return subprocess.run(command, env=env).returncode


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))