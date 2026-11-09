#!/usr/bin/env python3
"""Self-test for Script/agent/ya_lock.py: status and release must stay clean.

Two failures this pins, both in the machine slot pool:

  * release ran an EXIT trap that read a function local, so a finished build ended
    with "line 237: d: unbound variable" and the slot directory was never removed
    (it stayed until a later run reclaimed it by dead pid);
  * status has to answer for all three slot states -- free, live holder, stale
    holder -- without tripping \`set -u\` anywhere on the way.

Constructive only: every case drives the documented env overrides into a temp
directory, so no build, no real lock and no running agent is involved.

Usage:  python3 Script/agent/ya_lock_selftest.py      (also a gate in \`ya ci\`)
"""

from __future__ import annotations

import os
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
LOCK = ROOT / "Script" / "agent" / "ya_lock.py"
FAILURES: list[str] = []


# A caller may already be inside a lock session (ci run from a machine/main slot). Inheriting
# that makes `run` exec the command directly instead of acquiring, so the release path under
# test would never execute: the cases would stay green while testing nothing.
INHERITED_SESSION_VARS = (
    "YA_LOCK_KIND",
    "YA_MACHINE_BUILD_HELD",
    "YA_MACHINE_BUILD_SLOT",
    "YA_BUILD_LOCK_HELD",
    "YA_DESKTOP_LOCK_HELD",
    "YA_MAIN_LOCK_HELD",
)


def run(args: list[str], env_extra: dict[str, str]) -> subprocess.CompletedProcess[str]:
    env = os.environ.copy()
    for var in INHERITED_SESSION_VARS:
        env.pop(var, None)
    env.update(env_extra)
    return subprocess.run([sys.executable, str(LOCK), *args], cwd=str(ROOT), env=env,
                          capture_output=True, text=True)


def check(name: str, ok: bool, detail: str = "") -> None:
    if ok:
        print(f"ok   {name}")
        return
    FAILURES.append(name)
    print(f"FAIL {name}: {detail.strip() or '(no detail)'}", file=sys.stderr)


def check_no_unbound(name: str, proc: subprocess.CompletedProcess[str]) -> None:
    combined = f"{proc.stdout}\n{proc.stderr}"
    check(f"{name}: no 'unbound variable'", "unbound variable" not in combined, combined)


def dead_pid() -> int:
    """A pid that is guaranteed to be gone by the time it is written to a slot."""
    proc = subprocess.Popen([sys.executable, "-c", "pass"])
    proc.wait()
    return proc.pid


def occupy(slot_dir: Path, pid: int, owner: str) -> None:
    slot_dir.mkdir(parents=True, exist_ok=True)
    (slot_dir / "pid").write_text(f"{pid}\n", encoding="utf-8")
    (slot_dir / "owner").write_text(f"{owner}\n", encoding="utf-8")
    (slot_dir / "cmd").write_text("xmake b probe\n", encoding="utf-8")
    (slot_dir / "since").write_text(f"{int(time.time())}\n", encoding="utf-8")


def main() -> int:
    base = Path(tempfile.mkdtemp(prefix="ya-lock-selftest-"))
    machine = base / "machine"
    machine_env = {
        "YA_MACHINE_BUILD_DIR": str(machine),
        "YA_MACHINE_BUILD_SLOTS": "1",
        "YA_AGENT_NAME": "selftest",
    }
    build_lock = base / "build.lock.d"
    build_env = {"YA_BUILD_LOCK_DIR": str(build_lock), "YA_AGENT_NAME": "selftest"}
    slot0 = machine / "slot-0"
    try:
        # 1. status with every slot free.
        proc = run(["--kind", "machine", "status"], machine_env)
        check("status/free: exit 0", proc.returncode == 0, proc.stderr)
        check("status/free: reports slot-0 free", "slot-0: free" in proc.stdout, proc.stdout)
        check_no_unbound("status/free", proc)

        # 2. status with a live holder (this process). It must name the holder, not
        #    call the slot free, and it must not read anything unset.
        occupy(slot0, os.getpid(), "selftest-holder")
        proc = run(["--kind", "machine", "status"], machine_env)
        check("status/held: exit 0", proc.returncode == 0, proc.stderr)
        check("status/held: names the holder", "held by 'selftest-holder'" in proc.stdout, proc.stdout)
        check_no_unbound("status/held", proc)

        # 3. status with a stale holder: a dead pid means the slot is up for grabs.
        occupy(slot0, dead_pid(), "gone-holder")
        proc = run(["--kind", "machine", "status"], machine_env)
        check("status/stale: exit 0", proc.returncode == 0, proc.stderr)
        check("status/stale: reports slot-0 free", "slot-0: free" in proc.stdout, proc.stdout)
        check_no_unbound("status/stale", proc)
        shutil.rmtree(slot0, ignore_errors=True)

        # 4. the release path itself: acquire, run, release. The old trap printed the
        #    unbound error here and left the slot directory behind. The command asserts it
        #    really ran inside an acquired slot, so a skipped acquisition cannot pass.
        held = ("import os,sys,pathlib;"
                "d=pathlib.Path(os.environ['YA_MACHINE_BUILD_DIR'])/('slot-'+os.environ['YA_MACHINE_BUILD_SLOT']);"
                "print('held-inside' if (d/'pid').is_file() else 'no-slot')")
        proc = run(["--kind", "machine", "run", "--", sys.executable, "-c", held], machine_env)
        check("run/free: exit 0", proc.returncode == 0, proc.stderr)
        check("run/free: ran inside an acquired slot", "held-inside" in proc.stdout, proc.stdout)
        check_no_unbound("run/free", proc)
        check("run/free: released the slot", not slot0.exists(), f"{slot0} still exists")

        # 5. release after reclaiming a stale slot.
        occupy(slot0, dead_pid(), "gone-holder")
        proc = run(["--kind", "machine", "run", "--", sys.executable, "-c", held], machine_env)
        check("run/stale: exit 0", proc.returncode == 0, proc.stderr)
        check("run/stale: reclaimed and ran inside the slot", "held-inside" in proc.stdout, proc.stdout)
        check_no_unbound("run/stale", proc)
        check("run/stale: released the reclaimed slot", not slot0.exists(), f"{slot0} still exists")

        # 6. the command's exit code survives the slot round trip.
        proc = run(["--kind", "machine", "run", "--", sys.executable, "-c", "raise SystemExit(7)"], machine_env)
        check("run/exit-code: propagates 7", proc.returncode == 7, str(proc.returncode))
        check_no_unbound("run/exit-code", proc)
        check("run/exit-code: released the slot", not slot0.exists(), f"{slot0} still exists")

        # 7. the per-checkout build lock uses a different release path; hold it to the
        #    same standard (release, no unbound, exit code).
        build_held = ("import os,pathlib;"
                      "p=pathlib.Path(os.environ['YA_BUILD_LOCK_DIR'])/'pid';"
                      "print('build-held-inside' if p.is_file() else 'no-lock')")
        proc = run(["run", "--", sys.executable, "-c", build_held], build_env)
        check("build/run: exit 0", proc.returncode == 0, proc.stderr)
        check("build/run: ran inside the lock", "build-held-inside" in proc.stdout, proc.stdout)
        check_no_unbound("build/run", proc)
        check("build/run: released the lock", not build_lock.exists(), f"{build_lock} still exists")

        proc = run(["run", "--", sys.executable, "-c", "raise SystemExit(9)"], build_env)
        check("build/exit-code: propagates 9", proc.returncode == 9, str(proc.returncode))
        check_no_unbound("build/exit-code", proc)

        proc = run(["status"], build_env)
        check("build/status: free after release", "free" in proc.stdout, proc.stdout)
        check_no_unbound("build/status", proc)
    finally:
        shutil.rmtree(base, ignore_errors=True)

    if FAILURES:
        print(f"ya_lock selftest: {len(FAILURES)} failure(s)", file=sys.stderr)
        return 1
    print("ya_lock selftest: all cases passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
