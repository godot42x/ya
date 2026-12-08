"""The one build entry: machine budget, pinned project root, and the proof of what was built.

Two behaviours used to be split across two entry points that disagreed:

* `agent/ya_build.py` took a machine-wide slot, computed the -j budget, pinned the project root
  and wrote the build proof. Everything the gate reasons about came from it.
* `./ya b/r/test/ci` ran `xmake` directly. Same compile, no slot, no proof -- so a normal build
  could be green while the capability gate called its artifact STALE, and the "fix" was to build
  twice through different paths.

Both now call `build()`. XMake still decides the target graph, the compile flags and what is
incremental; this module decides only what surrounds an invocation: where the project root is,
how many compilers this machine may run at once, and whether the result is attestable.

The machine slot is a SUBPROCESS (`ya_lock.py --kind machine`) on purpose: it has to serialize
across processes and worktrees, and it already owns the pool, the waiting and the crash handling.
"""

from __future__ import annotations

import os
import subprocess
import sys
import time
from pathlib import Path

from . import cache, jobs as job_budget, lease, limits, proof, vulkan_sdk, workspace
from ya_tools import launch  # the one place this tooling records a child process
from ya_tools.log import log

JOB_ENV = "YA_BUILD_JOBS"
MAX_JOBS_ENV = "YA_BUILD_MAX_JOBS"
LINKJOBS_ENV = "YA_BUILD_LINKJOBS"
SLOTS_ENV = "YA_BUILD_SLOTS"
MAX_LOAD_ENV = "YA_BUILD_MAX_LOAD"
MAX_WAIT_ENV = "YA_BUILD_MAX_WAIT"
LOCK = workspace.SCRIPT / "agent" / "ya_lock.py"


def free_gb() -> int:
    """Free memory in whole GB, counting the pages the OS would reclaim."""
    if sys.platform == "darwin":
        page = int(launch.sample(["sysctl", "-n", "hw.pagesize"], capture_output=True,
                                  text=True).stdout.strip() or 4096)
        try:
            out = launch.sample(["vm_stat"], capture_output=True, text=True).stdout
        except OSError:
            return 8
        free = inactive = 0
        for line in out.splitlines():
            if line.startswith("Pages free:"):
                free = int(line.split(":")[1].strip().rstrip("."))
            elif line.startswith("Pages inactive:"):
                inactive = int(line.split(":")[1].strip().rstrip("."))
        return (free + inactive) * page // 1024 // 1024 // 1024
    if sys.platform == "win32":
        return job_budget.read_state().avail_mb // 1024
    try:
        with open("/proc/meminfo", encoding="utf-8") as handle:
            for line in handle:
                if line.startswith("MemAvailable:"):
                    return int(line.split()[1]) // 1024 // 1024
    except OSError:
        pass
    return 8


#: Windows has no load average, and a raw process count is not a substitute: a healthy
#: desktop runs ~100 processes, so the headroom wait would never end. The signal that
#: actually matters here is how many compilers and linkers are already running, which is
#: what load average stands in for on the other platforms.
_WINDOWS_LOAD_SCRIPT = (
    "$ErrorActionPreference = 'SilentlyContinue';"
    "@(Get-Process -Name cl,clang,clang++,link,lld-link,lld -ErrorAction SilentlyContinue)"
    ".Count"
)


def load_average() -> int:
    if sys.platform == "darwin":
        out = launch.sample(["sysctl", "-n", "vm.loadavg"], capture_output=True, text=True).stdout
        return int(float(out.replace("{", " ").replace("}", " ").split()[0]))
    if sys.platform == "win32":
        try:
            out = launch.sample(["powershell.exe", "-NoProfile", "-NonInteractive", "-Command",
                                 _WINDOWS_LOAD_SCRIPT], capture_output=True, text=True).stdout
            return int(float(out.strip()))
        except (OSError, ValueError, subprocess.SubprocessError):
            return 0
    try:
        return int(float(Path("/proc/loadavg").read_text(encoding="utf-8").split()[0]))
    except (OSError, ValueError, IndexError):
        return 0


def wait_for_headroom() -> None:
    """A slot only helps once the machine is healthy enough to run a compiler.

    With three agents already mid-build the load average can sit above 20; starting one more job
    then just moves the thrash around, so wait for the storm to pass first.

    Only the load average gates the wait. Free memory is printed for reference, never waited on:
    macOS deliberately keeps just 1-2 GB free and swaps the rest, so a low free count says nothing
    about whether another compiler can start.
    """
    limit = int(os.environ.get(MAX_LOAD_ENV, "8"))
    max_wait = int(os.environ.get(MAX_WAIT_ENV, "1800"))
    waited = 0
    while True:
        load = load_average()
        if load < limit:
            return
        if waited % 60 == 0:
            log("ya_build", f"waiting for headroom: load {load} (limit {limit}), "
                            f"free {free_gb()} GB (reference only)", file=sys.stderr)
        if waited >= max_wait:
            log("ya_build", f"giving up waiting for headroom after {waited}s; building anyway",
                file=sys.stderr)
            return
        time.sleep(10)
        waited += 10


def build(argv: list[str], *, env: dict[str, str] | None = None, record: bool = True,
          checkout: Path | None = None) -> int:
    """Build with the machine's budget, and attest the result when it can be attested.

    `argv` is the argument list of `xmake b` (a target, optionally flags such as `-r`), which is
    also what `agent/ya_build.py` passes. A successful exit is not the answer the gate needs: the
    proof is written only when the build succeeded AND the input selection did not move under it.

    The checkout lease is taken HERE, by the one build entry, and not by its callers. It used to be
    the callers' job and only some of them did it, which left `./ya b` -- a direct build with no
    project closure -- able to compile while another step reconfigured the same checkout. An
    invariant that every caller must remember is not an invariant; a nested build inside a package
    transaction passes through on its parent's token (see lease.py) and does not deadlock.
    """
    if not argv:
        raise ValueError("build() needs at least a target")
    root = (checkout or workspace.CHECKOUT).resolve()
    # Ownership before anything that can take minutes: an owner mismatch is a user error and must
    # be reported before the machine queue, not after it. The claim itself still happens under
    # the kernel lock (see lease._settle_owner), so this step is read-only.
    lease.check_owner("build " + " ".join(argv), checkout=root)
    # Machine headroom next: it is not this checkout's state, and waiting for the load average
    # while holding the checkout lock would make a configure queue behind the machine.
    wait_for_headroom()
    with lease.held("build " + " ".join(argv), checkout=root):
        code = _build_locked(root, argv, env=env, record=record)
        if code == 0:
            publish_debug_env(checkout=root)
    # Outside the lease on purpose: bounding the object cache is not a build step, and it must not
    # make a configure queue behind a delete. Only a successful build grows the cache, so only a
    # successful build checks it -- a red build has to stay red for its own reason. The checkout is
    # passed because the cache is per checkout, not one cache for the machine.
    if code == 0:
        cache.enforce_budget(root)
    return code


def _build_locked(root: Path, argv: list[str], *, env: dict[str, str] | None,
                  record: bool) -> int:
    """The build itself, with the checkout lease already held."""
    # The job budget is this module's call, from RAM *and* swap headroom (see build/jobs.py).
    # xmake.lua used to own it and added two jobs past the RAM budget unconditionally, which on a
    # machine already swapping 8 of 9 GiB turns every build into a page-in storm. The rule is gone
    # so there is one authority; an explicit YA_BUILD_JOBS still overrides everything.
    budget = job_budget.plan(job_budget.read_state(), job_budget.read_cpu_state(),
                             explicit=os.environ.get(JOB_ENV, ""),
                             max_jobs=os.environ.get(MAX_JOBS_ENV, ""))
    linkjobs = os.environ.get(LINKJOBS_ENV, "1")
    slots = os.environ.get(SLOTS_ENV, "2")

    # -j bounds the compiler COUNT; this bounds the memory they may commit between them.
    # Both are needed: the budget chose the number, and a single translation unit still
    # picks its own working set, so without a ceiling the worst case is unbounded.
    ceiling = limits.plan()
    if ceiling.applied and limits.apply_to_self(ceiling):
        limit_note = ceiling.reason
    else:
        limit_note = "no commit ceiling"

    log("ya_build", f"{budget.reason} --linkjobs={linkjobs}, {slots} machine slot(s), "
        f"{limit_note}", file=sys.stderr)

    child = dict(env if env is not None else workspace.child_env())
    child[SLOTS_ENV] = slots
    jobs = [f"-j{budget.jobs}"]
    command = [sys.executable, str(LOCK), "--kind", "machine", "run", "--",
               "xmake", "-P", str(root), *jobs, f"--linkjobs={linkjobs}", *argv]
    log("ya_build", f"project root {root}", file=sys.stderr)

    def run_build() -> int:
        # cwd is the project root on purpose: xmake resolves its build/cache directory against the
        # process cwd even when the project is pinned with -P, so a caller that stood in Script/
        # (./ya does) got a stray Script/build/.build_cache next to the real one.
        options = {}
        if sys.platform == "win32":
            # Job count bounds how many compilers exist; a single MSVC unity TU can still use
            # several threads. Below-normal priority keeps the build on every idle cycle while
            # letting the desktop preempt it, which is what "reserve CPU for the user" means
            # once the machine is already busy. Children inherit the class.
            options["creationflags"] = subprocess.BELOW_NORMAL_PRIORITY_CLASS
        return launch.run(command, env=child, cwd=str(root), **options).returncode

    if not record:
        return run_build()
    graph, active, error = proof.read_graph(root)
    if error:
        log("ya_build", "build graph unavailable, no proof will be written: " + error,
            file=sys.stderr)
        return run_build()
    roots = [token for token in argv if token in graph]
    if not roots:
        return run_build()
    code, status = proof.record(root, graph, active, roots, run_build,
                                graph_provider=lambda: proof.read_graph(root))
    tag = (active.get("plat", "?") + "/" + active.get("arch", "?") + "/"
           + (active.get("mode") or "default"))
    if status == "ok":
        log("ya_build", "proof written for " + ", ".join(roots) + " (" + tag + ")", file=sys.stderr)
    else:
        log("ya_build", "no proof for " + ", ".join(roots) + ": " + status, file=sys.stderr)
    return code


def publish_debug_env(*, checkout: Path | None = None) -> Path | None:
    """Write the environment a debugger reads, from the SDK this checkout actually uses.

    The debugger is the one consumer that cannot ask XMake at launch time, so it reads the answer
    a configure already produced. Written atomically and removed when the checkout has no SDK: a
    stale file pointing at a directory someone deleted is worse than no file, because it fails
    later and somewhere else.
    """
    root = (checkout or workspace.CHECKOUT).resolve()
    path = root / "Engine" / "Saved" / "vulkan-debug.env"
    # A reader, not a writer: this reads the configured graph and writes a file no build consumes.
    # Called from inside a configure transaction it is a nested acquire and costs nothing.
    with lease.reading("publish the debugger environment", checkout=root):
        body = vulkan_sdk.debug_env(checkout=root)
    if not body:
        path.unlink(missing_ok=True)
        return None
    path.parent.mkdir(parents=True, exist_ok=True)
    temporary = path.with_name(path.name + ".tmp")
    temporary.write_text(body, encoding="utf-8")
    os.replace(temporary, path)
    return path
