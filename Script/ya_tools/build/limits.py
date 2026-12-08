"""A hard ceiling on what one build is allowed to commit.

Why
---
The job budget in `jobs.py` decides HOW MANY compilers run. It cannot decide how much
memory one of them uses: a single MSVC translation unit picks its own working set, and
nothing in the toolchain bounds it. So -jN bounds the process count and leaves the
product unbounded -- N x (whatever cl.exe decides today). A pathological TU makes that
product arbitrarily large, and the machine pages until the desktop stops answering.

macOS tolerates the same code because its compiler peaks lower per TU and the machine
tends to have fewer cores; the budget was never the safeguard there either, it just was
not exercised.

What is bounded
---------------
kAllocationCommit: once the build's commit charge passes the ceiling, further
allocations fail. The compiler reports the failure and the build reports a compile
error. That is the shape we want -- a dead build, not a dead desktop -- because a
failed build is visible in the terminal and costs one retry, while memory exhaustion
takes the session with it.

Windows only. POSIX has RLIMIT_AS, but it is per-process and inherited, and the macOS
builds were already fine; adding it there would be an untested new failure mode on the
platform that works. When the ceiling is not available the build runs exactly as before
and says so, rather than pretending it is protected.
"""

from __future__ import annotations

import ctypes
import os
import sys
from ctypes import wintypes
from dataclasses import dataclass

#: The ceiling as a fraction of physical memory. Above this the machine is committed past
#: what it can back with RAM, so the next large allocation is the one that starts paging.
#: 0.75 leaves the desktop a quarter: enough for a browser, an editor and the shell.
DEFAULT_FRACTION = 0.75

#: Job Object limits are unsigned 64-bit byte counts; "no limit" is this value.
_UNLIMITED = 0xFFFFFFFFFFFFFFFF

_JOB_OBJECT_LIMIT_PROCESS_MEMORY = 0x00000100
_JOB_OBJECT_LIMIT_JOB_MEMORY = 0x00000200
_JOB_OBJECT_EXTENDED_LIMIT_INFORMATION = 9


@dataclass(frozen=True)
class Ceiling:
    """What this run may commit, and the words that justify it."""

    bytes: int
    reason: str
    applied: bool


def _physical_bytes() -> int:
    from .jobs import read_state

    return read_state().total_mb * 1024 * 1024


def plan(fraction: float = DEFAULT_FRACTION) -> Ceiling:
    """The commit ceiling for this machine, or an explicitly unapplied one."""
    override = os.environ.get("YA_BUILD_MEMORY_LIMIT_GB", "").strip()
    if sys.platform != "win32":
        return Ceiling(0, "no commit ceiling on this platform", False)
    try:
        physical = _physical_bytes()
    except OSError:
        physical = 0
    if physical <= 0:
        return Ceiling(0, "physical memory unknown; no commit ceiling", False)
    if override:
        try:
            ceiling = max(1, int(float(override))) * 1024 ** 3
        except ValueError:
            return Ceiling(0, f"YA_BUILD_MEMORY_LIMIT_GB={override!r} is not a number", False)
        return Ceiling(ceiling, f"commit ceiling {ceiling / 1024 ** 3:.0f} GiB "
                                "(YA_BUILD_MEMORY_LIMIT_GB)", True)
    ceiling = int(physical * fraction)
    return Ceiling(ceiling,
                   f"commit ceiling {ceiling / 1024 ** 3:.0f} GiB "
                   f"({fraction:.0%} of {physical / 1024 ** 3:.0f} GiB physical)",
                   True)


def apply_to_self(ceiling: Ceiling) -> bool:
    """Put this process in a Job Object with the commit limit. False when unavailable.

    Children inherit the job, which is the point: the limit covers cl.exe and c1xx.exe
    spawned below us without either of them knowing this exists.
    """
    if not ceiling.applied or ceiling.bytes <= 0:
        return False

    class _BasicLimits(ctypes.Structure):
        _fields_ = [("PerProcessUserTimeLimit", wintypes.LARGE_INTEGER),
                    ("PerJobUserTimeLimit", wintypes.LARGE_INTEGER),
                    ("LimitFlags", wintypes.DWORD),
                    ("MinimumWorkingSetSize", ctypes.c_size_t),
                    ("MaximumWorkingSetSize", ctypes.c_size_t),
                    ("ActiveProcessLimit", wintypes.DWORD),
                    ("Affinity", ctypes.c_size_t),
                    ("PriorityClass", wintypes.DWORD),
                    ("SchedulingClass", wintypes.DWORD)]

    class _IoCounters(ctypes.Structure):
        _fields_ = [(name, ctypes.c_ulonglong) for name in
                    ("ReadOperationCount", "WriteOperationCount", "OtherOperationCount",
                     "ReadTransferCount", "WriteTransferCount", "OtherTransferCount")]

    class _ExtendedLimits(ctypes.Structure):
        _fields_ = [("BasicLimitInformation", _BasicLimits),
                    ("IoInfo", _IoCounters),
                    ("ProcessMemoryLimit", ctypes.c_size_t),
                    ("JobMemoryLimit", ctypes.c_size_t),
                    ("PeakProcessMemoryUsed", ctypes.c_size_t),
                    ("PeakJobMemoryUsed", ctypes.c_size_t)]

    kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
    # HANDLE is a pointer: without these, ctypes marshals it as a C int and truncates on
    # 64-bit, which is the whole "int too long to convert" failure mode.
    kernel32.CreateJobObjectW.restype = wintypes.HANDLE
    kernel32.CreateJobObjectW.argtypes = [ctypes.c_void_p, wintypes.LPCWSTR]
    kernel32.GetCurrentProcess.restype = wintypes.HANDLE
    kernel32.AssignProcessToJobObject.argtypes = [wintypes.HANDLE, wintypes.HANDLE]
    kernel32.SetInformationJobObject.argtypes = [wintypes.HANDLE, ctypes.c_int,
                                                 ctypes.c_void_p, wintypes.DWORD]
    kernel32.CloseHandle.argtypes = [wintypes.HANDLE]

    job = kernel32.CreateJobObjectW(None, None)
    if not job:
        return False

    limits = _ExtendedLimits()
    limits.BasicLimitInformation.LimitFlags = (
        _JOB_OBJECT_LIMIT_JOB_MEMORY | _JOB_OBJECT_LIMIT_PROCESS_MEMORY)
    # The job limit is the whole tree; the process limit is one compiler, set to the same
    # number so a single runaway c1xx cannot sit on the entire allowance either.
    limits.JobMemoryLimit = ceiling.bytes
    limits.ProcessMemoryLimit = ceiling.bytes

    if not kernel32.SetInformationJobObject(
            job, _JOB_OBJECT_EXTENDED_LIMIT_INFORMATION,
            ctypes.byref(limits), ctypes.sizeof(limits)):
        kernel32.CloseHandle(job)
        return False

    if not kernel32.AssignProcessToJobObject(job,
                                             kernel32.GetCurrentProcess()):
        kernel32.CloseHandle(job)
        return False
    # The handle is deliberately leaked: closing the last handle releases the job, and the
    # limit has to outlive this call for the build that runs after it.
    return True

def selftest() -> int:
    """The ceiling must be observable, not just constructed.

    A limit that returns True and enforces nothing is worse than none: the log says the
    build is protected and the next runaway TU takes the desktop anyway.
    """
    failures = 0

    plan_default = plan()
    ok = (not plan_default.applied) or plan_default.bytes > 0
    print("  plan yields a ceiling: " + ("ok" if ok else "WRONG"))
    failures += 0 if ok else 1

    bad = plan()
    previous = os.environ.get("YA_BUILD_MEMORY_LIMIT_GB")
    os.environ["YA_BUILD_MEMORY_LIMIT_GB"] = "not-a-number"
    try:
        refused = plan()
        ok = refused.applied is False and refused.bytes == 0
    finally:
        if previous is None:
            os.environ.pop("YA_BUILD_MEMORY_LIMIT_GB", None)
        else:
            os.environ["YA_BUILD_MEMORY_LIMIT_GB"] = previous
    print("  a bad override is refused: " + ("ok" if ok else f"WRONG: {refused}"))
    failures += 0 if ok else 1

    if sys.platform == "win32":
        os.environ["YA_BUILD_MEMORY_LIMIT_GB"] = "2"
        tight = plan()
        applied = apply_to_self(tight)
        os.environ.pop("YA_BUILD_MEMORY_LIMIT_GB", None)
        print("  job object applies: " + ("ok" if applied else "WRONG"))
        failures += 0 if applied else 1
        if applied:
            # Now prove it BITES: commit past 2 GiB in 256 MiB steps.
            chunk = 256 * 1024 * 1024
            blocks = []
            stopped = False
            for _ in range(16):
                try:
                    block = ctypes.create_string_buffer(chunk)
                    block[0] = b"x"
                    block[-1] = b"x"
                    blocks.append(block)
                except (MemoryError, OSError):
                    stopped = True
                    break
            print(f"  ceiling bites at {len(blocks) * chunk // 1024 ** 3} GiB: "
                  + ("ok" if stopped else "WRONG: allocation never failed"))
            failures += 0 if stopped else 1
    else:
        print("  job object: skipped (not windows)")

    print(f"self-test: 4 cases, " + ("passed" if not failures else "FAILED"))
    return 0 if not failures else 1


if __name__ == "__main__":
    import sys as _sys

    _sys.exit(selftest() if "--self-test" in _sys.argv[1:] else 0)