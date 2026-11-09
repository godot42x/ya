"""One checkout, one transaction: configure -> build -> use the artifacts -> put the state back.

XMake's configure state (`.xmake/**` plus `compile_commands.json`) lives in the CHECKOUT, not in
the output directory: `-o build/web` moves the artifacts and nothing else. So two writers in one
checkout do not merely race on files -- the web package configures the tree for wasm, and every
native build that starts while it runs reads a wasm configuration and fails somewhere unrelated.
The machine slot does not help here: it solves too-many-compilers-on-one-laptop, and it is shared
across checkouts while this state is per checkout.

WHAT THIS GUARANTEES
--------------------
Exclusion is a kernel lock (flock; msvcrt.locking on Windows) on one file, so "who holds it" is a
question only the kernel answers and a holder's death releases it. There is no stale-lock state to
reclaim and therefore no judgement step that could delete someone else's lock.

Two modes exist because configure is not the same as use:

* `held()`    -- exclusive: configure, build, package (configure -> build -> collect -> restore).
* `reading()` -- shared: running a binary that was already built, reading its artifacts. Any
                  number of readers at once; no writer.

A mode can be INHERITED but never UPGRADED. A transaction is either exclusive from its outermost
acquisition or it is shared; asking for exclusive while a shared transaction is already held -- in
this process or by an ancestor whose token this process inherited -- raises
`LeaseUpgradeRefused`. That is deliberate: a kernel shared lock plus a second exclusive acquire in
the same process family either deadlocks (our own lock blocks us) or, worse, appears to succeed
while other readers are still running. A caller that needs to write inside a read must make the
write the outermost transaction and the read nested (exclusive -> shared is always allowed).

Reentrancy has two forms and both are free:

* same process -- the outermost call owns the lock; nested calls only count depth, and the
  strongest mode held is the one that matters.
* child process -- the holder exports `YA_CHECKOUT_LEASE` with its token; a child that fails its
  own non-blocking attempt (so somebody IS holding the lock) and finds that exact token in the
  metadata is inside its parent's transaction and passes through. Rule 1 covers a stale token: if
  nobody holds the lock, the non-blocking attempt succeeds, so a child of a CRASHED holder takes
  the lock instead of pretending to be inside it.

WHAT IT IS NOT
--------------
It is not a reader/writer queue with priorities, it does not work on a checkout whose `build/`
directory is read-only, and it does not cover the network filesystem case where flock is advisory.
Neither does the rest of this repository's locking.

CACHES key on `generation()`: every completed configure calls `note_configure()`, so an answer
obtained before a configure (including a FAILED answer) is not reused after it -- which is what the
web package needs, since it configures for wasm and restores inside one process.
"""

from __future__ import annotations

import json
import os
import sys
import time
import uuid
from contextlib import contextmanager
from dataclasses import dataclass
from pathlib import Path
from typing import Iterator

from . import workspace

LEASE_ENV = "YA_CHECKOUT_LEASE"
TIMEOUT_ENV = "YA_CHECKOUT_LEASE_TIMEOUT"
DEFAULT_TIMEOUT = 1800.0
LOCK_RELATIVE = Path("build") / ".locks" / "checkout-lease.lock"
METADATA_RELATIVE = Path("build") / ".locks" / "checkout-lease.json"
GENERATION_RELATIVE = Path("build") / ".locks" / "configure-generation"

EXCLUSIVE = "exclusive"
SHARED = "shared"

try:  # POSIX
    import fcntl
except ImportError:  # pragma: no cover - Windows
    fcntl = None
    import msvcrt


class LeaseTimeout(RuntimeError):
    """Another transaction held this checkout for longer than we were willing to wait."""


class LeaseUpgradeRefused(RuntimeError):
    """A shared transaction is already held; exclusive cannot be taken without releasing it."""


@dataclass
class _Held:
    depth: int
    token: str
    mode: str            # the STRONGEST mode currently held for this checkout in this process
    handle: object | None  # the kernel handle; only the outermost owner has one
    owns: bool           # False when we are inside an ancestor's transaction


_HELD: dict[Path, _Held] = {}


def lock_path(checkout: Path | None = None) -> Path:
    return (checkout or workspace.CHECKOUT) / LOCK_RELATIVE


def metadata_path(checkout: Path | None = None) -> Path:
    return (checkout or workspace.CHECKOUT) / METADATA_RELATIVE


def generation_path(checkout: Path | None = None) -> Path:
    return (checkout or workspace.CHECKOUT) / GENERATION_RELATIVE


# Backwards-compatible name: callers used it when this was a directory.
lease_path = lock_path


def generation(checkout: Path | None = None) -> int:
    """How many configures this checkout has completed, as far as the caches are concerned."""
    try:
        return int(generation_path(checkout).read_text(encoding="utf-8").strip() or 0)
    except (OSError, ValueError):
        return 0


def note_configure(checkout: Path | None = None) -> int:
    """Record that the configure state just changed, invalidating everything cached about it.

    Call it AFTER `xmake f` and after a restore: the counter is the identity caches key on, so it
    has to move when the state moves.
    """
    path = generation_path(checkout)
    path.parent.mkdir(parents=True, exist_ok=True)
    value = generation(checkout) + 1
    temporary = path.with_name(path.name + "." + uuid.uuid4().hex + ".tmp")
    temporary.write_text(str(value) + "\n", encoding="utf-8")
    os.replace(temporary, path)
    return value


def _read_metadata(checkout: Path | None = None) -> dict:
    try:
        payload = json.loads(metadata_path(checkout).read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return {}
    return payload if isinstance(payload, dict) else {}


def describe(checkout: Path | None = None) -> str:
    """Who holds this checkout, in the words a waiting caller can act on."""
    owner = _read_metadata(checkout)
    if not owner:
        return "an unnamed transaction (no metadata yet)"
    mode = owner.get("mode") or EXCLUSIVE
    return (mode + ": pid " + str(owner.get("pid")) + " (" + str(owner.get("command") or "unknown step")
            + ")")


def _open(path: Path):
    path.parent.mkdir(parents=True, exist_ok=True)
    return open(path, "a+b")


def _try_lock(handle, exclusive: bool) -> bool:
    """Take the kernel lock without waiting. True when we now hold it."""
    if fcntl is not None:
        operation = fcntl.LOCK_EX if exclusive else fcntl.LOCK_SH
        try:
            fcntl.flock(handle.fileno(), operation | fcntl.LOCK_NB)
            return True
        except OSError:
            return False
    # Windows has no shared locking through msvcrt: every acquirer is exclusive, so `reading()`
    # degrades to "do not run two of these at once" there. Documented, not silently different.
    try:
        handle.seek(0)
        msvcrt.locking(handle.fileno(), msvcrt.LK_NBLCK, 1)
        return True
    except OSError:
        return False


def _unlock(handle) -> None:
    try:
        if fcntl is not None:
            fcntl.flock(handle.fileno(), fcntl.LOCK_UN)
        else:  # pragma: no cover - Windows
            handle.seek(0)
            msvcrt.locking(handle.fileno(), msvcrt.LK_UNLCK, 1)
    except OSError:
        pass


def _write_metadata(checkout: Path, token: str, command: str, mode: str) -> None:
    path = metadata_path(checkout)
    path.parent.mkdir(parents=True, exist_ok=True)
    payload = {"pid": os.getpid(), "token": token, "command": command, "mode": mode,
               "started": time.time()}
    # Unique per writer: two readers write this file concurrently (the lock does not exclude them
    # from each other), so a shared ".tmp" name would be a race this loses half the time.
    temporary = path.with_name(path.name + "." + token + ".tmp")
    temporary.write_text(json.dumps(payload), encoding="utf-8")
    os.replace(temporary, path)


def held(command: str = "", *, checkout: Path | None = None,
         timeout: float | None = None):
    """Exclusive: configure, build, package. Nothing else may configure or build meanwhile."""
    return _transaction(EXCLUSIVE, command, checkout=checkout, timeout=timeout)


def reading(command: str = "", *, checkout: Path | None = None,
            timeout: float | None = None):
    """Shared: run a binary that was already built, read its artifacts. Readers do not exclude."""
    return _transaction(SHARED, command, checkout=checkout, timeout=timeout)


def _upgrade_refused(mode: str, where: str) -> LeaseUpgradeRefused:
    return LeaseUpgradeRefused(
        "refusing to upgrade a shared transaction to exclusive " + where + " (an exclusive "
        "transaction is already open for this checkout). Take the writer OUTSIDE the reader and "
        "nest the reader inside it: exclusive -> shared is allowed, shared -> exclusive cannot be "
        "made safe without releasing a lock other readers may be sharing.")


@contextmanager
def _transaction(mode: str, command: str, *, checkout: Path | None,
                 timeout: float | None) -> Iterator[None]:
    root = (checkout or workspace.CHECKOUT).resolve()
    path = lock_path(root)
    inherited = os.environ.get(LEASE_ENV, "")
    current = _HELD.get(path)
    if current is not None:
        if mode == EXCLUSIVE and current.mode == SHARED:
            raise _upgrade_refused("in this process", "")
        current.depth += 1
        try:
            yield
        finally:
            current.depth -= 1
            if current.depth == 0:
                _HELD.pop(path, None)
                _release(root, current, inherited)
        return

    handle = _open(path)
    token = uuid.uuid4().hex
    deadline = time.monotonic() + (timeout if timeout is not None
                                   else float(os.environ.get(TIMEOUT_ENV, DEFAULT_TIMEOUT)))
    announced = False
    while True:
        if _try_lock(handle, mode == EXCLUSIVE):
            _write_metadata(root, token, command, mode)
            state = _Held(1, token, mode, handle, True)
            _HELD[path] = state
            os.environ[LEASE_ENV] = token
            try:
                yield
            finally:
                _HELD.pop(path, None)
                _release(root, state, inherited)
            return
        owner = _read_metadata(root)
        if inherited and owner.get("token") == inherited:
            # Somebody holds it, and it is the transaction this process was started inside.
            holder_mode = owner.get("mode") or EXCLUSIVE
            if mode == EXCLUSIVE and holder_mode != EXCLUSIVE:
                _unlock(handle)
                handle.close()
                raise _upgrade_refused("in an ancestor's transaction", "")
            state = _Held(1, inherited, holder_mode, None, False)
            _HELD[path] = state
            try:
                yield
            finally:
                _HELD.pop(path, None)
            return
        if time.monotonic() >= deadline:
            _unlock(handle)
            handle.close()
            raise LeaseTimeout("another transaction has held this checkout for too long: "
                               + describe(root) + ". Wait for it, or raise $" + TIMEOUT_ENV + ".")
        if not announced:
            print("[lease] waiting for " + describe(root) + " to finish", file=sys.stderr)
            announced = True
        time.sleep(0.1)


def _release(root: Path, state: _Held, inherited: str) -> None:
    if not state.owns:
        return  # inside an ancestor's transaction: it releases, not us
    metadata = _read_metadata(root)
    if metadata.get("token") == state.token:
        try:
            metadata_path(root).unlink()
        except OSError:
            pass
    if inherited:
        os.environ[LEASE_ENV] = inherited
    else:
        os.environ.pop(LEASE_ENV, None)
    if state.handle is not None:
        _unlock(state.handle)
        try:
            state.handle.close()
        except OSError:
            pass
