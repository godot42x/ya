#!/usr/bin/env python3
"""Locks for parallel agents / worktrees, in Python.

Four kinds, because they protect four different scarce resources:

  build    one checkout's build tree (per-worktree, so parallel worktrees and
           agents never queue behind each other)
  main     landing to the shared main branch (global across this clone; the lock
           lives in the git common dir, so every lead queues behind one lock)
  desktop  the real OS desktop (global; windowed tests from any worktree must not
           fight over focus, the pointer or the GPU driver)
  machine  a machine-wide build slot pool (default 2 slots), because three
           worktrees can each own their build tree and still melt one laptop
           together. Agents build through Script/agent/ya_build.py, which takes a
           slot and picks -j from free memory.

    Script/agent/ya_lock.py [--kind build|desktop|main|machine] run -- <command...>
    Script/agent/ya_lock.py status
    Script/agent/ya_lock.py [--kind ...] status [build|desktop|main|machine]

The lock is a directory (os.mkdir is atomic) holding the owner's pid plus a few info
files, so a waiting agent can see who it is waiting for. A dead owner (killed
process, crashed agent) is detected by pid and its lock is reclaimed.

Environment:
  YA_AGENT_NAME            label shown to others (default: $USER)
  YA_LOCK_KIND             same as --kind
  YA_BUILD_LOCK_DIR        override the build lock path
  YA_DESKTOP_LOCK_DIR      override the desktop lock path
  YA_BUILD_LOCK_TIMEOUT    seconds to wait before giving up, exit 75 (default 3600)
  YA_MACHINE_BUILD_SLOTS   machine slot pool size (default 2)

Hold it only for commands that finish on their own (build, test, a run with
--exit-after-frame). Never wrap a long-lived process.

Why Python and not shell: the engine builds on three platforms and only one has a
POSIX shell, so a .sh wrapper is an entry point half the checkouts cannot run. Every
primitive this file needs already has a direct equivalent (os.mkdir for the atomic
claim, os.kill(pid, 0) for liveness), so nothing here needs the shell at all.
"""

from __future__ import annotations

import os
import shutil
import signal
import subprocess
import sys
import time
from pathlib import Path

KINDS = ("build", "desktop", "main", "machine")

EXIT_USAGE = 64
EXIT_TIMEOUT = 75
EXIT_INTERRUPTED = 130

# The slot directory that must be removed on the way out. Module-level on purpose:
# the cleanup has to work even when the acquisition raised, which is the Python form
# of the shell bug this replaces (an EXIT trap reading a function local that no longer
# existed, so the release never ran and the slot leaked).
_cleanup_path: Path | None = None


def _git(args: list[str], cwd: Path) -> str:
    try:
        result = subprocess.run(["git", *args], cwd=str(cwd), capture_output=True, text=True)
    except OSError:
        return ""
    return result.stdout.strip() if result.returncode == 0 else ""


def _checkout_root() -> Path:
    return Path(_git(["rev-parse", "--show-toplevel"], Path.cwd()) or Path.cwd())


def _pid_alive(pid: int) -> bool:
    """Whether `pid` names a live process.

    os.kill(pid, 0) raises ProcessLookupError for a gone pid and PermissionError for one
    owned by somebody else -- the latter still means "alive", which is why it is not
    treated as a failure.
    """
    if pid <= 0:
        return False
    try:
        os.kill(pid, 0)
    except ProcessLookupError:
        return False
    except PermissionError:
        return True
    except OSError:
        return False
    return True


def _read_int(path: Path) -> int | None:
    try:
        return int(path.read_text(encoding="utf-8").strip())
    except (OSError, ValueError):
        return None


def _read_text(path: Path, default: str = "") -> str:
    try:
        return path.read_text(encoding="utf-8").strip()
    except OSError:
        return default


def _holder_alive(lock: Path) -> bool:
    pid = _read_int(lock / "pid")
    return pid is not None and _pid_alive(pid)


def _describe_holder(lock: Path) -> str:
    pid = _read_text(lock / "pid", "?")
    owner = _read_text(lock / "owner", "unknown (older wrapper)")
    command = _read_text(lock / "cmd", "?")
    since = _read_int(lock / "since") or 0
    checkout = _read_text(lock / "checkout")
    where = f" checkout={checkout}" if checkout else ""
    if since > 0:
        return f"held by '{owner}' (pid {pid}) for {int(time.time()) - since}s: {command}{where}"
    return f"held by '{owner}' (pid {pid}): {command}{where}"


def _describe_machine(lock: Path, slots: int) -> None:
    for index in range(slots):
        slot = lock / f"slot-{index}"
        pid = _read_int(slot / "pid")
        if slot.is_dir() and (pid is None or _pid_alive(pid)):
            owner = _read_text(slot / "owner", "?")
            command = _read_text(slot / "cmd", "?")
            since = _read_int(slot / "since") or 0
            if since > 0:
                print(f"slot-{index}: held by '{owner}' (pid {pid}) for {int(time.time()) - since}s: {command}")
            else:
                print(f"slot-{index}: held by '{owner}' (pid {pid}): {command}")
        else:
            print(f"slot-{index}: free")


def _write_owner_files(path: Path, owner: str, command: list[str], checkout: Path) -> None:
    (path / "pid").write_text(f"{os.getpid()}\n", encoding="utf-8")
    (path / "owner").write_text(f"{owner}\n", encoding="utf-8")
    (path / "cmd").write_text(" ".join(command) + "\n", encoding="utf-8")
    (path / "checkout").write_text(f"{checkout}\n", encoding="utf-8")
    (path / "since").write_text(f"{int(time.time())}\n", encoding="utf-8")


def _run_command(command: list[str], held_var: str, extra_env: dict[str, str] | None = None) -> int:
    env = os.environ.copy()
    env[held_var] = "1"
    if extra_env:
        env.update(extra_env)
    try:
        return subprocess.run(command, env=env).returncode
    except KeyboardInterrupt:
        return EXIT_INTERRUPTED
    except FileNotFoundError as exc:
        print(f"[ya_lock] cannot run {command[0]!r}: {exc}", file=sys.stderr)
        return 127


def _run_pooled(kind: str, lock: Path, slots: int, timeout: int, owner: str,
                checkout: Path, command: list[str]) -> int:
    global _cleanup_path
    lock.mkdir(parents=True, exist_ok=True)

    waited = 0
    announced = -1
    slot_dir: Path | None = None
    while slot_dir is None:
        for index in range(slots):
            candidate = lock / f"slot-{index}"
            try:
                candidate.mkdir()
            except FileExistsError:
                pid = _read_int(candidate / "pid")
                if pid is not None and not _pid_alive(pid):
                    shutil.rmtree(candidate, ignore_errors=True)
                continue
            slot_dir = candidate
            break
        if slot_dir is not None:
            break
        if waited // 30 != announced:
            announced = waited // 30
            print(f"[ya_lock:{kind}] waiting {waited}s (all {slots} slots busy):", file=sys.stderr)
            _describe_machine(lock, slots)
        if waited >= timeout:
            print(f"[ya_lock:{kind}] gave up after {waited}s", file=sys.stderr)
            return EXIT_TIMEOUT
        time.sleep(3)
        waited += 3

    # Set before the owner files are written, so a failure between here and the
    # command still releases the slot.
    _cleanup_path = slot_dir
    _write_owner_files(slot_dir, owner, command, checkout)
    if waited > 0:
        print(f"[ya_lock:{kind}] acquired slot {slot_dir.name.rsplit(chr(45), 1)[-1]} after {waited}s", file=sys.stderr)

    try:
        return _run_command(command, "YA_MACHINE_BUILD_HELD",
                            {"YA_MACHINE_BUILD_SLOT": slot_dir.name.rsplit("-", 1)[-1]})
    finally:
        shutil.rmtree(slot_dir, ignore_errors=True)
        _cleanup_path = None


def _run_single(kind: str, lock: Path, timeout: int, owner: str,
                checkout: Path, command: list[str]) -> int:
    global _cleanup_path
    lock.parent.mkdir(parents=True, exist_ok=True)

    waited = 0
    announced = -1
    while True:
        try:
            os.mkdir(lock)
            break
        except FileExistsError:
            if not _holder_alive(lock):
                # The owner is gone; reclaim. A racing reclaimer simply loses the mkdir.
                shutil.rmtree(lock, ignore_errors=True)
                continue
            if waited // 30 != announced:
                announced = waited // 30
                print(f"[ya_lock:{kind}] waiting {waited}s: {_describe_holder(lock)}", file=sys.stderr)
            if waited >= timeout:
                print(f"[ya_lock:{kind}] gave up after {waited}s", file=sys.stderr)
                return EXIT_TIMEOUT
            time.sleep(3)
            waited += 3

    _cleanup_path = lock
    try:
        _write_owner_files(lock, owner, command, checkout)
        if waited > 0:
            print(f"[ya_lock:{kind}] acquired after {waited}s", file=sys.stderr)
        held_var = {"build": "YA_BUILD_LOCK_HELD", "main": "YA_MAIN_LOCK_HELD"}.get(
            kind, "YA_DESKTOP_LOCK_HELD")
        return _run_command(command, held_var)
    finally:
        shutil.rmtree(lock, ignore_errors=True)
        _cleanup_path = None


def _status(kind: str, lock: Path, slots: int) -> int:
    if kind == "machine":
        _describe_machine(lock, slots)
        return 0
    if lock.is_dir() and _holder_alive(lock):
        print(f"{kind}: {_describe_holder(lock)}")
        return 1
    print(f"{kind}: free ({lock})")
    return 0


def _lock_path(kind: str, checkout: Path) -> Path:
    if kind == "build":
        return Path(os.environ.get("YA_BUILD_LOCK_DIR") or checkout / "build" / ".ya-build.lock.d")
    if kind == "main":
        common = _git(["rev-parse", "--path-format=absolute", "--git-common-dir"], checkout)
        return Path(os.environ.get("YA_MAIN_LOCK_DIR") or f"{common}/ya-main.lock.d")
    if kind == "desktop":
        return Path(os.environ.get("YA_DESKTOP_LOCK_DIR") or "/tmp/ya-desktop.lock.d")
    return Path(os.environ.get("YA_MACHINE_BUILD_DIR") or "/tmp/ya-machine-build.slots")


def _timeout(kind: str) -> int:
    default = {"build": 3600, "main": 1800, "desktop": 3600, "machine": 7200}[kind]
    variable = {
        "build": "YA_BUILD_LOCK_TIMEOUT",
        "main": "YA_MAIN_LOCK_TIMEOUT",
        "desktop": "YA_DESKTOP_LOCK_TIMEOUT",
        "machine": "YA_MACHINE_BUILD_TIMEOUT",
    }[kind]
    try:
        return int(os.environ.get(variable, default))
    except ValueError:
        return default


def _held_var(kind: str) -> str:
    return {
        "build": "YA_BUILD_LOCK_HELD",
        "main": "YA_MAIN_LOCK_HELD",
        "desktop": "YA_DESKTOP_LOCK_HELD",
        "machine": "YA_MACHINE_BUILD_HELD",
    }[kind]


def _install_cleanup_traps() -> None:
    """Release on SIGINT/SIGTERM, the way the shell trap did.

    The release itself lives in a finally block; this only turns a signal into an
    exception so that block runs instead of the process dying with the lock held.
    """
    def handler(signum, _frame):
        raise SystemExit(EXIT_INTERRUPTED)

    for sig in (signal.SIGINT, signal.SIGTERM):
        try:
            signal.signal(sig, handler)
        except (ValueError, OSError):
            pass


def _usage(message: str) -> int:
    print(message, file=sys.stderr)
    print("usage: ya_lock.py [--kind build|desktop|main|machine] "
          "{run -- <command...> | status [build|desktop|main|machine]}", file=sys.stderr)
    return EXIT_USAGE


def main(argv: list[str]) -> int:
    args = list(argv)
    kind = os.environ.get("YA_LOCK_KIND", "build")

    # Accept the kind either before or after the subcommand, like the shell version.
    if len(args) >= 2 and args[0] == "--kind":
        kind = args[1]
        args = args[2:]
    if kind not in KINDS:
        return _usage(f"unknown lock kind '{kind}' (expected {', '.join(KINDS)})")

    if not args:
        return _usage("missing subcommand")

    checkout = _checkout_root()
    lock = _lock_path(kind, checkout)
    slots = int(os.environ.get("YA_MACHINE_BUILD_SLOTS", "2") or 2)
    if kind in ("build", "main") and lock.parent:
        lock.parent.mkdir(parents=True, exist_ok=True)

    subcommand = args[0]
    rest = args[1:]
    if subcommand == "status":
        if rest:
            kind = rest[0]
            if kind not in KINDS:
                return _usage(f"unknown lock kind '{kind}'")
            lock = _lock_path(kind, checkout)
        return _status(kind, lock, slots)

    if subcommand != "run":
        return _usage(f"unknown subcommand '{subcommand}'")
    if rest and rest[0] == "--":
        rest = rest[1:]
    if not rest:
        return _usage("missing command after 'run --'")

    if os.environ.get(_held_var(kind)) == "1":
        return _run_command(rest, _held_var(kind))

    _install_cleanup_traps()
    owner = os.environ.get("YA_AGENT_NAME") or os.environ.get("USER") or "unknown"
    timeout = _timeout(kind)
    try:
        if kind == "machine":
            return _run_pooled(kind, lock, slots, timeout, owner, checkout, rest)
        return _run_single(kind, lock, timeout, owner, checkout, rest)
    finally:
        # Defence in depth: every path above releases in its own finally, but a signal
        # landing between "slot acquired" and the command would otherwise leave the
        # directory behind.
        if _cleanup_path is not None:
            shutil.rmtree(_cleanup_path, ignore_errors=True)


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))