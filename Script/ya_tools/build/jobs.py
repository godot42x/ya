"""How many compilers this machine may run at once, from memory and swap headroom.

The rule this replaces lived in `xmake.lua` and added two jobs past the RAM budget
unconditionally, on the argument that swap is cheap. On a 16 GiB box with swap already
8 of 9 GiB used that is backwards: a spill job costs more in page-in than it buys in
parallelism, and every window on the desktop stalls while it does.

So the budget reads swap as well as RAM:

* base jobs come from physical memory minus a reserve, and from memory reclaimable now;
* spill jobs are only allowed when swap itself has room AND is not already mostly used;
* heavy swap use cuts the budget instead of adding to it.

The reasons are logged as one line, because a number nobody can argue with is a guess
that happens to run.
"""

from __future__ import annotations

import json
import os
import subprocess
import sys
from dataclasses import dataclass

from ya_tools import launch

PER_JOB_MB = 512
RESERVE_MB = 3072


@dataclass(frozen=True)
class MemoryState:
    total_mb: int
    avail_mb: int
    swap_total_mb: int
    swap_used_mb: int

    @property
    def swap_used_fraction(self) -> float:
        return (self.swap_used_mb / self.swap_total_mb) if self.swap_total_mb > 0 else 0.0

    @property
    def swap_free_mb(self) -> int:
        return max(0, self.swap_total_mb - self.swap_used_mb)


@dataclass(frozen=True)
class JobPlan:
    jobs: int
    reason: str


def _run(argv: list[str]) -> str:
    # A measurement, not a recorded launch: sysctl/vm_stat are polled to size the budget and
    # their ANSWERS are what the reason line reports. launch.sample exists for exactly this and
    # is what the build service already uses for the same two commands.
    try:
        return launch.sample(argv, capture_output=True, text=True, timeout=10).stdout
    except (OSError, subprocess.SubprocessError):
        return ""


def _darwin_state() -> MemoryState | None:
    page = _run(["sysctl", "-n", "hw.pagesize"]).strip()
    total = _run(["sysctl", "-n", "hw.memsize"]).strip()
    if not page or not total:
        return None
    page_bytes, total_bytes = int(page), int(total)
    stats = _run(["vm_stat"])
    if not stats:
        return None
    counts: dict[str, int] = {}
    for line in stats.splitlines():
        key, _, value = line.partition(":")
        # The header line ("Mach Virtual Memory Statistics: (page size ...)") also carries a
        # colon, so only "Pages ..." rows with a numeric value are counts.
        key = key.strip().lower()
        if not key.startswith("pages "):
            continue
        value = value.strip().rstrip(".")
        if value.isdigit():
            counts[key] = int(value)
    # Reclaimable without paging: free, inactive, speculative, purgeable. Active pages are
    # deliberately excluded -- counting them would predict headroom that is not there.
    reclaimable = sum(counts.get(key, 0) for key in
                      ("pages free", "pages inactive", "pages speculative", "pages purgeable"))
    swap_total = swap_used = 0
    swap_line = _run(["sysctl", "-n", "vm.swapusage"])
    for token, name in (("total =", "total"), ("used =", "used")):
        if token in swap_line:
            part = swap_line.split(token, 1)[1].strip().split()[0].rstrip("M")
            value = int(float(part))
            if name == "total":
                swap_total = value
            else:
                swap_used = value
    return MemoryState(total_mb=total_bytes // 1024 // 1024,
                       avail_mb=reclaimable * page_bytes // 1024 // 1024,
                       swap_total_mb=swap_total, swap_used_mb=swap_used)


def _linux_state() -> MemoryState | None:
    try:
        with open("/proc/meminfo", encoding="utf-8") as handle:
            fields = {line.split(":")[0]: line.split()[1] for line in handle if ":" in line}
    except OSError:
        return None
    kb = lambda key: int(fields.get(key, 0)) // 1024  # noqa: E731
    return MemoryState(total_mb=kb("MemTotal"), avail_mb=kb("MemAvailable"),
                       swap_total_mb=kb("SwapTotal"), swap_used_mb=kb("SwapTotal") - kb("SwapFree"))


#: The page file is what "swap" means here. Win32_PageFileUsage reports it in MiB already,
#: so unlike the /proc numbers it needs no unit conversion.
_WINDOWS_SCRIPT = (
    "$ErrorActionPreference = 'Stop';"
    "$os = Get-CimInstance Win32_OperatingSystem;"
    "$pages = @(Get-CimInstance Win32_PageFileUsage);"
    "[pscustomobject]@{"
    " total_mb = [int]($os.TotalVisibleMemorySize / 1024);"
    " avail_mb = [int]($os.FreePhysicalMemory / 1024);"
    " swap_total_mb = [int](($pages | Measure-Object AllocatedBaseSize -Sum).Sum);"
    " swap_used_mb = [int](($pages | Measure-Object CurrentUsage -Sum).Sum)"
    "} | ConvertTo-Json -Compress"
)


def _windows_state() -> MemoryState | None:
    """Memory and page file on Windows, through the CIM view of the same facts.

    There is no /proc here, but the numbers the budget needs are the same ones: physical
    total, what is available now, and how much of the page file is in use. Without this the
    health line reported 0.0 GiB of everything, which the plan reads as "one job, always".
    """
    try:
        out = _run(["powershell.exe", "-NoProfile", "-NonInteractive", "-Command",
                    _WINDOWS_SCRIPT]).strip()
    except (OSError, subprocess.SubprocessError):
        return None
    if not out:
        return None
    try:
        fields = json.loads(out)
        return MemoryState(total_mb=int(fields["total_mb"]), avail_mb=int(fields["avail_mb"]),
                           swap_total_mb=int(fields["swap_total_mb"]),
                           swap_used_mb=int(fields["swap_used_mb"]))
    except (ValueError, KeyError, TypeError):
        return None


def read_state() -> MemoryState:
    if sys.platform == "darwin":
        state = _darwin_state()
    elif sys.platform == "win32":
        state = _windows_state()
    else:
        state = _linux_state()
    return state or MemoryState(total_mb=0, avail_mb=0, swap_total_mb=0, swap_used_mb=0)


def plan(state: MemoryState, ncpu: int, explicit: str | None = None,
         max_jobs: str | None = None) -> JobPlan:
    """The job budget, and the words that justify it."""
    ncpu = max(1, ncpu)
    if explicit:
        try:
            requested = max(1, int(explicit))
        except ValueError:
            requested = 0
        if requested:
            return JobPlan(requested, f"jobs={requested} (YA_BUILD_JOBS, no sensing)")

    def jobs_for(mb: int) -> int:
        return max(1, mb // PER_JOB_MB) if mb > 0 else 1

    ram_budget = state.total_mb - RESERVE_MB
    base = max(1, min(ncpu, jobs_for(ram_budget), jobs_for(state.avail_mb)))

    swap_frac = state.swap_used_fraction
    spill = 0
    if state.swap_total_mb > 0 and swap_frac <= 0.75:
        if swap_frac <= 0.50 and state.swap_free_mb >= 2 * PER_JOB_MB:
            spill = 2
        elif state.swap_free_mb >= PER_JOB_MB:
            spill = 1

    # More jobs than cores buys no throughput; spill jobs only fill idle cores.
    jobs = min(ncpu, base + spill)
    trim = ""
    if swap_frac > 0.85:
        jobs = max(1, min(jobs, 2))
        trim = "swap nearly full, hard cap 2"
    elif swap_frac > 0.75:
        jobs = max(1, jobs - 1)
        trim = "swap over 3/4, one job less"

    clamp = ""
    if max_jobs:
        try:
            ceiling = max(1, int(max_jobs))
        except ValueError:
            ceiling = 0
        if ceiling and jobs > ceiling:
            jobs = ceiling
            clamp = f"YA_BUILD_MAX_JOBS={ceiling}"

    reason = (f"jobs={jobs} (ram base {base}: avail {state.avail_mb / 1024:.1f} GiB / "
              f"total {state.total_mb / 1024:.1f} GiB, reserve {RESERVE_MB // 1024} GiB, "
              f"cpu {ncpu}; swap {state.swap_used_mb / 1024:.1f}/{state.swap_total_mb / 1024:.1f} GiB"
              f" -> spill {spill}"
              + (f"; {trim}" if trim else "") + (f"; clamp {clamp}" if clamp else "") + ")")
    return JobPlan(jobs, reason)


def cpu_count() -> int:
    try:
        return max(1, os.cpu_count() or 1)
    except (OSError, ValueError):
        return 1
