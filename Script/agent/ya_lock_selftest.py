#!/usr/bin/env python3
"""Self-test for Script/agent/ya_lock.py: status and release must stay clean.

Two failures this pins, both in the machine slot pool:

  * release ran an EXIT trap that read a function local, so a finished build ended
    with "line 237: d: unbound variable" and the slot directory was never removed
    (it stayed until a later run reclaimed it by dead pid);
  * status has to answer for all three slot states -- free, live holder, stale
    holder -- without tripping `set -u` anywhere on the way.

Constructive only: every case drives the documented env overrides into a temp
directory, so no build, no real lock and no running agent is involved.

Usage:  python3 Script/agent/ya_lock_selftest.py      (also a gate in `ya ci`)
"""

from __future__ import annotations

import os
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))  # Script/, home of ya_cli.launch
from ya_tools import launch  # the one place this tooling records a child process
from ya_tools import launch  # the one place this tooling records a child process

ROOT = Path(__file__).resolve().parents[2]
LOCK = ROOT / "Script" / "agent" / "ya_lock.py"
FAILURES: list[str] = []


# A caller may already be inside a lock session (ci run from a machine/main slot). Inheriting
# that makes `run` exec the command directly instead of acquiring, so the release path under
# test would never execute: the cases would stay green while testing nothing.
INHERITED_SESSION_VARS = (
    "YA_LOCK_KIND",
    "YA_LOCK_HOLDER_PID",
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
    return launch.run([sys.executable, str(LOCK), *args], cwd=str(ROOT), env=env,
                          capture_output=True, text=True)


def spawn(args: list[str], env_extra: dict[str, str]) -> subprocess.Popen[str]:
    env = os.environ.copy()
    for var in INHERITED_SESSION_VARS:
        env.pop(var, None)
    env.update(env_extra)
    return launch.spawn([sys.executable, str(LOCK), *args], cwd=str(ROOT), env=env,
                            stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)


def import_lock():
    """The module itself, so a test can hold the guard the way a claimant does."""
    if str(LOCK.parent) not in sys.path:
        sys.path.insert(0, str(LOCK.parent))
    import ya_lock

    return ya_lock


def check(name: str, ok: bool, detail: str = "") -> None:
    if ok:
        print(f"ok   {name}")
        return
    FAILURES.append(name)
    print(f"FAIL {name}: {detail.strip() or '(no detail)'}", file=sys.stderr)


def double_holds(text: str) -> list[str]:
    """Lines that report a lost or stolen hold. Matched per LINE: the waiting notice echoes the
    command line, which contains the marker words themselves."""
    return [line.strip() for line in text.splitlines()
            if line.strip() in ("DOUBLE-HOLD", "LOST-HOLD")]


def check_no_unbound(name: str, proc: subprocess.CompletedProcess[str]) -> None:
    combined = f"{proc.stdout}\n{proc.stderr}"
    check(f"{name}: no 'unbound variable'", "unbound variable" not in combined, combined)


def dead_pid() -> int:
    """A pid that is guaranteed to be gone by the time it is written to a slot."""
    proc = launch.spawn([sys.executable, "-c", "pass"])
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
    # YA_MACHINE_BUILD_DIR is the parent; ya_lock appends the pool directory name.
    pool = machine / "ya-machine-build.slots"
    slot0 = pool / "slot-0"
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
                "d=pathlib.Path(os.environ['YA_MACHINE_BUILD_DIR'])/'ya-machine-build.slots'/('slot-'+os.environ['YA_MACHINE_BUILD_SLOT']);"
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
        # 8. The claim transaction is serialized. Deterministic: the parent holds the guard,
        #    so a claimant must be BLOCKED inside the transaction rather than proceeding on a
        #    decision it made before the winner wrote anything.
        ya_lock = import_lock()
        shutil.rmtree(build_lock, ignore_errors=True)
        stale = dead_pid()
        occupy(build_lock, stale, "gone-holder")
        blocked_while_held = None
        with ya_lock._guard(build_lock):
            child = spawn(["run", "--", sys.executable, "-c", "pass"], build_env)
            time.sleep(0.6)
            blocked_while_held = child.poll() is None and (build_lock / "pid").read_text().strip() == str(stale)
        child_out, child_err = child.communicate(timeout=60)
        check("guard: a claimant waits while the transaction is held", bool(blocked_while_held),
              f"child exited early or the stale holder was already replaced: {child_out}{child_err}")
        check("guard: it proceeds once the guard is released", child.returncode == 0, child_err)
        check("guard: and releases the lock again", not build_lock.exists(), f"{build_lock} still exists")

        # 9. The reported TOCTOU, replayed deterministically: the winner reclaims the stale
        #    holder and creates its own INSIDE the transaction, then the loser -- which had
        #    already decided the old holder was stale -- must not delete the fresh one.
        shutil.rmtree(build_lock, ignore_errors=True)
        occupy(build_lock, dead_pid(), "gone-holder")
        with ya_lock._guard(build_lock):
            shutil.rmtree(build_lock, ignore_errors=True)
            occupy(build_lock, os.getpid(), "winner")
        loser = run(["run", "--", sys.executable, "-c", "pass"],
                    {**build_env, "YA_BUILD_LOCK_TIMEOUT": "1"})
        check("stale race: the loser leaves the winner's fresh holder alone",
              (build_lock / "owner").read_text(encoding="utf-8").strip() == "winner",
              f"owner is now {(build_lock / 'owner').read_text(encoding='utf-8').strip()!r}")
        check("stale race: the loser waits (exit 75) instead of double-holding",
              loser.returncode == 75, f"exit {loser.returncode}: {loser.stdout}{loser.stderr}")
        shutil.rmtree(build_lock, ignore_errors=True)

        # 10. Real multi-process contention over the same stale holder: each claimant checks
        #     that the lock still names ITS pid, before and after doing work. A double hold
        #     shows up as the other pid's number in a lock this process believes it owns.
        # The recorded pid is the ya_lock process that launched the command. A Windows venv
        # python can be a trampoline, so getppid() is not that process; ya_lock hands its own
        # pid to the command instead. A different pid here means a different HOLDER.
        probe = ("import os,pathlib,time;"
                 "p=pathlib.Path(os.environ['YA_BUILD_LOCK_DIR'])/'pid';"
                 "held=os.environ.get('YA_LOCK_HOLDER_PID','');"
                 "print('holder-ok' if p.read_text().strip()==held else 'DOUBLE-HOLD');"
                 "time.sleep(0.2);"
                 "print('still-ok' if p.is_file() and p.read_text().strip()==held else 'LOST-HOLD')")
        occupy(build_lock, dead_pid(), "gone-holder")
        children = [spawn(["run", "--", sys.executable, "-c", probe], build_env) for _ in range(3)]
        outputs = [child.communicate(timeout=120) for child in children]
        combined = "\n".join(stdout for stdout, _ in outputs)
        check("contention: every claimant eventually ran",
              all(child.returncode == 0 for child in children),
              combined + "\n".join(stderr for _, stderr in outputs))
        check("contention: nobody saw another pid inside the lock it held",
              not double_holds(combined), str(double_holds(combined)))
        check("contention: the lock is free at the end", not build_lock.exists(), f"{build_lock} still exists")

        # 11. The same invariant on the pooled kind, one slot, a stale slot at the start.
        slot_probe = ("import os,pathlib,time;"
                      "d=pathlib.Path(os.environ['YA_MACHINE_BUILD_DIR'])/'ya-machine-build.slots'/('slot-'+os.environ['YA_MACHINE_BUILD_SLOT']);"
                      "p=d/'pid';"
                      "held=os.environ.get('YA_LOCK_HOLDER_PID','');"
                      "print('holder-ok' if p.read_text().strip()==held else 'DOUBLE-HOLD');"
                      "time.sleep(0.2);"
                      "print('still-ok' if p.is_file() and p.read_text().strip()==held else 'LOST-HOLD')")
        occupy(slot0, dead_pid(), "gone-holder")
        pooled = [spawn(["--kind", "machine", "run", "--", sys.executable, "-c", slot_probe], machine_env)
                  for _ in range(3)]
        pooled_outputs = [child.communicate(timeout=120) for child in pooled]
        pooled_combined = "\n".join(stdout for stdout, _ in pooled_outputs)
        check("pool contention: every claimant eventually ran",
              all(child.returncode == 0 for child in pooled),
              pooled_combined + "\n".join(stderr for _, stderr in pooled_outputs))
        check("pool contention: nobody saw another pid in its slot",
              not double_holds(pooled_combined), str(double_holds(pooled_combined)))
        check("pool contention: the slot is free at the end", not slot0.exists(), f"{slot0} still exists")

        # 12. A SIGKILLed holder must not wedge the next command: the guard is a kernel lock,
        #     so it dies with the process instead of needing a timeout of its own.
        shutil.rmtree(build_lock, ignore_errors=True)
        holder = spawn(["run", "--", sys.executable, "-c", "import time; time.sleep(120)"], build_env)
        deadline = time.time() + 15
        while time.time() < deadline and not (build_lock / "pid").is_file():
            time.sleep(0.05)
        check("kill: the holder took the lock", (build_lock / "pid").is_file(), "no lock dir appeared")
        holder.kill()
        holder.wait()
        started = time.time()
        after = run(["run", "--", sys.executable, "-c", "print('after-kill')"],
                    {**build_env, "YA_BUILD_LOCK_TIMEOUT": "10"})
        elapsed = time.time() - started
        check("kill: the next command reclaims and runs", after.returncode == 0 and "after-kill" in after.stdout,
              after.stdout + after.stderr)
        check("kill: the reclaim was immediate, not a timeout", elapsed < 8.0, f"{elapsed:.1f}s")
        check("kill: the lock is released again", not build_lock.exists(), f"{build_lock} still exists")

        # 13. The guard file itself is permanent and OUTSIDE the directory it protects: a guard
        #     inside would be deleted by the very transaction it serializes.
        guard = build_lock.parent / (build_lock.name + ya_lock.GUARD_SUFFIX)
        check("guard: the guard file lives beside the lock, not inside it",
              guard.is_file() and not (build_lock / guard.name).exists(), str(guard))
    finally:
        shutil.rmtree(base, ignore_errors=True)

    if FAILURES:
        print(f"ya_lock selftest: {len(FAILURES)} failure(s)", file=sys.stderr)
        return 1
    print("ya_lock selftest: all cases passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
