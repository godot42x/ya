"""How many compilers this machine may run at once, from CPU, memory and swap headroom.

The rule this replaces lived in `xmake.lua` and added two jobs past the RAM budget
unconditionally, on the argument that swap is cheap. On a 16 GiB box with swap already
8 of 9 GiB used that is backwards: a spill job costs more in page-in than it buys in
parallelism, and every window on the desktop stalls while it does.

So the budget reads swap as well as RAM:

* base jobs come from physical memory minus a reserve, and from memory reclaimable now;
* cores are counted as PHYSICAL cores, not logical ones: two hyperthreads on one core do not
  give two compilers the same throughput, and a logical-core budget overcommits a P/E machine;
* what other processes are already using is subtracted, so a busy desktop gets fewer jobs;
* two physical cores stay unclaimed for the desktop even when the machine is otherwise idle;
* spill jobs are only allowed when swap itself has room AND is not already mostly used;
* heavy swap use cuts the budget instead of adding to it.

The reasons are logged as one line, because a number nobody can argue with is a guess
that happens to run.
"""

from __future__ import annotations

import os
import subprocess
import sys
import time
from dataclasses import dataclass

from ya_tools import launch

PER_JOB_MB = 512
RESERVE_MB = 3072
# Each compiler is budgeted as 20% of the whole machine, not one logical CPU: the measured process
# load on this 24-thread box is about that, and filling the remaining percentage exactly is what
# made the terminal unusable. Two physical cores are also a hard floor of headroom. An explicit
# YA_BUILD_JOBS still wins because that is the operator asking for something else.
PER_JOB_CPU_PERCENT = 20.0
DESKTOP_RESERVE_CORES = 2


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
class CpuState:
    physical_cores: int
    logical_cores: int
    usage_fraction: float
    source: str = "measured"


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


def _windows_state() -> MemoryState | None:
    """Memory and page file on Windows through direct system calls, not WMI.

    Get-CimInstance spawns a PowerShell and queries the WMI service for the same numbers,
    which is noticeable load on exactly the machine that is short of CPU. GlobalMemoryStatusEx
    gives physical memory in one call, but its page-file fields are the commit limit and
    include physical memory, so page-file usage comes from SystemPageFileInformation instead.
    """
    import ctypes
    from ctypes import wintypes

    class _MemoryStatus(ctypes.Structure):
        _fields_ = [("length", ctypes.c_ulong), ("memory_load", ctypes.c_ulong),
                    ("total_phys", ctypes.c_ulonglong), ("avail_phys", ctypes.c_ulonglong),
                    ("total_page_file", ctypes.c_ulonglong),
                    ("avail_page_file", ctypes.c_ulonglong),
                    ("total_virtual", ctypes.c_ulonglong),
                    ("avail_virtual", ctypes.c_ulonglong),
                    ("avail_extended_virtual", ctypes.c_ulonglong)]

    class _UnicodeString(ctypes.Structure):
        _fields_ = [("length", wintypes.USHORT), ("maximum_length", wintypes.USHORT),
                    ("buffer", wintypes.LPWSTR)]

    class _PageFile(ctypes.Structure):
        _fields_ = [("next_entry_offset", wintypes.ULONG), ("total_size", wintypes.ULONG),
                    ("total_in_use", wintypes.ULONG), ("peak_usage", wintypes.ULONG),
                    ("name", _UnicodeString)]

    class _SystemInfo(ctypes.Structure):
        _fields_ = [("architecture", wintypes.WORD), ("reserved", wintypes.WORD),
                    ("page_size", wintypes.DWORD), ("minimum_address", ctypes.c_void_p),
                    ("maximum_address", ctypes.c_void_p), ("active_mask", ctypes.c_size_t),
                    ("processor_count", wintypes.DWORD), ("processor_type", wintypes.DWORD),
                    ("allocation_granularity", wintypes.DWORD),
                    ("processor_level", wintypes.WORD), ("processor_revision", wintypes.WORD)]

    status = _MemoryStatus()
    status.length = ctypes.sizeof(_MemoryStatus)
    if not ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(status)):
        return None

    # SystemPageFileInformation (18) is in pages, one entry per page file.
    buffer_size = 64 * 1024
    page_file_total = page_file_used = 0
    for _ in range(4):
        buffer = ctypes.create_string_buffer(buffer_size)
        needed = wintypes.ULONG()
        result = ctypes.windll.ntdll.NtQuerySystemInformation(
            18, buffer, buffer_size, ctypes.byref(needed))
        if (result & 0xFFFFFFFF) != 0xC0000004:  # STATUS_INFO_LENGTH_MISMATCH
            break
        buffer_size = max(buffer_size * 2, needed.value)
    if (result & 0xFFFFFFFF) == 0:
        offset = 0
        while True:
            entry = _PageFile.from_buffer(buffer, offset)
            page_file_total += entry.total_size
            page_file_used += entry.total_in_use
            if entry.next_entry_offset == 0:
                break
            offset += entry.next_entry_offset
    else:
        return None

    info = _SystemInfo()
    ctypes.windll.kernel32.GetSystemInfo(ctypes.byref(info))
    mib = 1024 * 1024
    return MemoryState(total_mb=status.total_phys // mib, avail_mb=status.avail_phys // mib,
                       swap_total_mb=page_file_total * info.page_size // mib,
                       swap_used_mb=page_file_used * info.page_size // mib)


def _windows_cpu_state() -> CpuState | None:
    """Physical cores and current load without WMI.

    `Get-CimInstance Win32_Processor` takes seconds when it is idle and can exceed the probe
    timeout while seven compilers are running -- exactly when the budget is needed. The Win32
    calls below are two cheap syscalls and a quarter-second sample.
    """
    import ctypes
    from ctypes import wintypes

    class _CacheDescriptor(ctypes.Structure):
        _fields_ = [("Level", ctypes.c_ubyte), ("Associativity", ctypes.c_ubyte),
                    ("LineSize", ctypes.c_ushort), ("CacheSize", ctypes.c_uint32),
                    ("Type", ctypes.c_int)]

    class _ProcessorCore(ctypes.Structure):
        _fields_ = [("Flags", ctypes.c_ubyte)]

    class _NumaNode(ctypes.Structure):
        _fields_ = [("NodeNumber", ctypes.c_uint32)]

    class _InfoUnion(ctypes.Union):
        _fields_ = [("ProcessorCore", _ProcessorCore), ("NumaNode", _NumaNode),
                    ("Cache", _CacheDescriptor), ("Reserved", ctypes.c_uint64 * 2)]

    class _ProcessorInfo(ctypes.Structure):
        _fields_ = [("ProcessorMask", ctypes.c_size_t), ("Relationship", ctypes.c_int),
                    ("Info", _InfoUnion)]

    class _FileTime(ctypes.Structure):
        _fields_ = [("low", wintypes.DWORD), ("high", wintypes.DWORD)]

    kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)

    size = wintypes.DWORD(0)
    kernel32.GetLogicalProcessorInformation(None, ctypes.byref(size))
    if size.value == 0:
        return None
    buffer = ctypes.create_string_buffer(size.value)
    if not kernel32.GetLogicalProcessorInformation(buffer, ctypes.byref(size)):
        return None
    count = size.value // ctypes.sizeof(_ProcessorInfo)
    entries = (_ProcessorInfo * count).from_buffer(buffer)
    physical = sum(1 for entry in entries if entry.Relationship == 0)  # RelationProcessorCore

    logical = max(1, os.cpu_count() or 1)
    if physical <= 0:
        return None

    def sample() -> tuple[int, int, int] | None:
        idle, kernel, user = _FileTime(), _FileTime(), _FileTime()
        if not kernel32.GetSystemTimes(ctypes.byref(idle), ctypes.byref(kernel), ctypes.byref(user)):
            return None

        def value(field: _FileTime) -> int:
            return (field.high << 32) | field.low

        return value(idle), value(kernel), value(user)

    first = sample()
    if first is None:
        return None
    time.sleep(0.25)
    second = sample()
    if second is None:
        return None
    idle_delta = second[0] - first[0]
    total_delta = (second[1] - first[1]) + (second[2] - first[2])
    if total_delta <= 0:
        return None
    usage = 1.0 - idle_delta / total_delta
    return CpuState(physical, logical, min(1.0, max(0.0, usage)))


def _darwin_cpu_state() -> CpuState | None:
    physical = _run(["sysctl", "-n", "hw.physicalcpu"]).strip()
    logical = _run(["sysctl", "-n", "hw.logicalcpu"]).strip()
    if not physical or not logical:
        return None
    # `ps %cpu` is a recent per-process percentage; summing it and dividing by 100 gives the
    # number of busy cores, which is the same shape as the Windows/perf counter above.
    usage = _run(["ps", "-A", "-o", "%cpu="])
    try:
        busy = sum(float(line) for line in usage.splitlines() if line.strip()) / 100.0
    except ValueError:
        return None
    return CpuState(max(1, int(physical)), max(1, int(logical)), min(1.0, max(0.0, busy / max(1, int(physical)))))


def _linux_cpu_state() -> CpuState | None:
    physical = 0
    logical  = 0
    try:
        with open("/proc/cpuinfo", encoding="utf-8") as handle:
            cores: set[tuple[str, str]] = set()
            current: dict[str, str] = {}
            for line in handle:
                if not line.strip():
                    logical += 1
                    if "physical id" in current and "core id" in current:
                        cores.add((current["physical id"], current["core id"]))
                    current = {}
                    continue
                key, _, value = line.partition(":")
                current[key.strip()] = value.strip()
            if current:
                logical += 1
            if "physical id" in current and "core id" in current:
                cores.add((current["physical id"], current["core id"]))
        physical = len(cores)
    except OSError:
        return None
    # ARM64 kernels and many containers expose no physical id/core id. One job is a wrong answer
    # for a machine that has eight cores; fall back to the logical processor count instead.
    logical = max(1, logical or os.cpu_count() or 1)
    if physical <= 0:
        physical = logical

    def sample() -> tuple[int, int] | None:
        try:
            with open("/proc/stat", encoding="utf-8") as handle:
                fields = [int(value) for value in handle.readline().split()[1:]]
        except (OSError, ValueError, IndexError):
            return None
        total = sum(fields)
        idle = fields[3] + (fields[4] if len(fields) > 4 else 0)
        return total, idle

    first = sample()
    if first is None:
        return None
    time.sleep(0.25)
    second = sample()
    if second is None or second[0] <= first[0]:
        return None
    busy = 1.0 - (second[1] - first[1]) / (second[0] - first[0])
    return CpuState(max(1, physical), logical, min(1.0, max(0.0, busy)))


def read_cpu_state() -> CpuState:
    if sys.platform == "darwin":
        state = _darwin_cpu_state()
    elif sys.platform == "win32":
        state = _windows_cpu_state()
    else:
        state = _linux_cpu_state()
    if state is not None:
        return state
    logical = max(1, os.cpu_count() or 1)
    # A failed probe must not turn into "the machine is idle": assume a quarter of it is already
    # in use, which is the conservative direction for a budget whose purpose is keeping the
    # desktop responsive.
    return CpuState(logical, logical, 0.25, "logical fallback")


def read_state() -> MemoryState:
    if sys.platform == "darwin":
        state = _darwin_state()
    elif sys.platform == "win32":
        state = _windows_state()
    else:
        state = _linux_state()
    return state or MemoryState(total_mb=0, avail_mb=0, swap_total_mb=0, swap_used_mb=0)


def plan(state: MemoryState, cpu: CpuState, explicit: str | None = None,
         max_jobs: str | None = None) -> JobPlan:
    """The job budget, and the words that justify it."""
    physical = max(1, cpu.physical_cores)
    usage = min(1.0, max(0.0, cpu.usage_fraction))
    if explicit:
        try:
            requested = max(1, int(explicit))
        except ValueError:
            requested = 0
        if requested:
            return JobPlan(requested, f"jobs={requested} (YA_BUILD_JOBS, no sensing)")

    def jobs_for(mb: int) -> int:
        return max(1, mb // PER_JOB_MB) if mb > 0 else 1

    remaining_percent = max(0.0, (1.0 - usage) * 100.0)
    cpu_jobs = int(remaining_percent / PER_JOB_CPU_PERCENT)
    core_cap = max(1, physical - DESKTOP_RESERVE_CORES)
    usable_cores = max(1, min(core_cap, cpu_jobs))
    ram_budget = state.total_mb - RESERVE_MB
    ram_ceiling = min(jobs_for(ram_budget), jobs_for(state.avail_mb))
    base = max(1, min(usable_cores, ram_ceiling))

    swap_frac = state.swap_used_fraction
    spill = 0
    if state.swap_total_mb > 0 and swap_frac <= 0.75:
        if swap_frac <= 0.50 and state.swap_free_mb >= 2 * PER_JOB_MB:
            spill = 2
        elif state.swap_free_mb >= PER_JOB_MB:
            spill = 1

    # More jobs than usable cores buys no throughput; spill jobs only fill idle cores.
    jobs = min(usable_cores, base + spill)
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

    busy_note = "" if cpu.source == "measured" else f" ({cpu.source})"
    reason = (f"jobs={jobs} (cpu {physical} physical/{cpu.logical_cores} logical, "
              f"{usage * 100:.0f}% busy{busy_note}, {PER_JOB_CPU_PERCENT:.0f}%/job -> {cpu_jobs} by cpu, "
              f"{core_cap} core cap ({DESKTOP_RESERVE_CORES} reserved) -> {usable_cores} usable; ram: avail "
              f"{state.avail_mb / 1024:.1f} GiB / total {state.total_mb / 1024:.1f} GiB, "
              f"reserve {RESERVE_MB // 1024} GiB -> {ram_ceiling} jobs; "
              f"swap {state.swap_used_mb / 1024:.1f}/{state.swap_total_mb / 1024:.1f} GiB -> spill {spill}"
              + (f"; {trim}" if trim else "") + (f"; clamp {clamp}" if clamp else "") + ")")
    return JobPlan(jobs, reason)
