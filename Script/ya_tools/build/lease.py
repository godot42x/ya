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

OWNERSHIP
---------
The kernel lock answers "may two transactions run at once"; the owner record
(`build/.locks/checkout-owner.json`) answers "may THIS identity build here without asking".
It is deliberately NOT a lock and must never become one: it is a plain file that stays behind
when a session dies, so it carries no liveness judgement, no TTL and no staleness reclaim.
The only rule is that `--claim-owner` always succeeds (an explicit takeover, logged), while an
unowned or foreign checkout is refused as a user error BEFORE any wait for the lock. `./ya setup`
may claim a checkout nobody owns; nothing else claims by default.

CACHES key on `generation()`: every completed configure calls `note_configure()`, so an answer
obtained before a configure (including a FAILED answer) is not reused after it -- which is what the
web package needs, since it configures for wasm and restores inside one process.
"""

from __future__ import annotations

import getpass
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

OWNER_ENV = "YA_CHECKOUT_OWNER"
OWNER_LABEL_ENV = "YA_CHECKOUT_OWNER_LABEL"
STEAL_ENV = "YA_CHECKOUT_STEAL"
OWNER_RELATIVE = Path("build") / ".locks" / "checkout-owner.json"
OWNER_LOG_RELATIVE = Path("build") / ".locks" / "checkout-owner.log"
OWNER_LOG_LIMIT = 50

#: Code, not a switch. An environment variable that turned enforcement off would be a second,
#: undocumented way to build somebody else's checkout. Tests patch this attribute off to prove
#: the refusal cases actually reach the check; no production entry point may change it.
_ENFORCE_OWNERSHIP = True
_CLAIM_REQUESTED = False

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


class CheckoutOwnerError(RuntimeError):
    """A build was refused because this checkout belongs to another identity, or to nobody."""


class CheckoutOwnerUnknown(CheckoutOwnerError):
    """No usable owner record: refused, never silently claimed (claim it explicitly, or setup)."""


class CheckoutOwnedByOther(CheckoutOwnerError):
    """Somebody else owns this checkout; take it over explicitly or build as that identity."""

    def __init__(self, message: str) -> None:
        super().__init__(message)
        self.owner = ""
        self.claimed_at = ""
        self.checkout = ""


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

# -- ownership: who may build this checkout without asking ---------------------------------

@dataclass(frozen=True)
class Identity:
    """Who is asking to build: an id, how it was resolved, and an optional display name."""

    id: str
    source: str
    label: str | None = None


def _label() -> str | None:
    value = os.environ.get(OWNER_LABEL_ENV, "").strip()
    return value or None


def identity() -> Identity:
    """Explicit override, else the DSH session, else the local user name -- in that order."""
    explicit = os.environ.get(OWNER_ENV, "").strip()
    if explicit:
        return Identity(explicit, "YA_CHECKOUT_OWNER (explicit)", _label())
    session = os.environ.get("DSH_SESSION_ID", "").strip()
    if session:
        return Identity("dsh:" + session, "DSH_SESSION_ID (session)", _label())
    try:
        user = getpass.getuser()
    except Exception:  # pragma: no cover - no passwd entry and no USER
        user = os.environ.get("USER") or os.environ.get("USERNAME") or "unknown"
    return Identity("local:" + user, "the local user name", _label())


def owner_path(checkout: Path | None = None) -> Path:
    return (checkout or workspace.CHECKOUT) / OWNER_RELATIVE


def owner_log_path(checkout: Path | None = None) -> Path:
    return (checkout or workspace.CHECKOUT) / OWNER_LOG_RELATIVE


def _load_owner(checkout: Path | None = None) -> tuple[dict | None, str]:
    """(record, problem). No record is (None, ""); an unreadable one is (None, reason)."""
    path = owner_path(checkout)
    try:
        text = path.read_text(encoding="utf-8")
    except FileNotFoundError:
        return None, ""
    except OSError as error:
        return None, "cannot be read (" + str(error) + ")"
    try:
        payload = json.loads(text)
    except ValueError:
        return None, "is not valid JSON"
    if not isinstance(payload, dict):
        return None, "is not a JSON object"
    owner = payload.get("owner")
    if not isinstance(owner, str) or not owner.strip():
        return None, "has no owner id"
    payload["owner"] = owner.strip()
    return payload, ""


def read_owner(checkout: Path | None = None) -> dict | None:
    root = (checkout or workspace.CHECKOUT).resolve()
    record, problem = _load_owner(root)
    if problem:
        raise CheckoutOwnerUnknown(_no_owner_message(root, identity(), problem))
    return record


def _no_owner_message(root: Path, who: Identity, problem: str = "") -> str:
    state = "has no owner record" if not problem else "owner record " + problem
    return "\n".join((
        "checkout " + str(root) + " " + state + ".",
        "  building here is refused rather than silently claiming it.",
        "  you are \"" + who.id + "\", resolved from " + who.source + ".",
        "  claim it:",
        "    ./ya b --claim-owner        (also on: test, run, run-editor, cfg)",
        "    ./ya setup                  claims a checkout that has no owner yet",
        "  set " + OWNER_ENV + " to build as a different identity.",
    ))


def _other_message(root: Path, record: dict, who: Identity, reason: str = "") -> str:
    label = record.get("label")
    owned = record["owner"] + (" (" + str(label) + ")" if label else "")
    lines = [
        "checkout " + str(root) + " is owned by \"" + owned + "\", claimed "
        + str(record.get("claimed_at") or "an unknown time") + ".",
        "  you are \"" + who.id + "\", resolved from " + who.source + ".",
    ]
    if reason:
        lines.append("  " + reason)
    lines.extend((
        "  two ways forward:",
        "    ./ya b --claim-owner        take it over; the takeover is appended to "
        + OWNER_LOG_RELATIVE.as_posix(),
        "    " + OWNER_ENV + "=" + record["owner"]
        + " ./ya b        if that owner id is actually you, build as it instead",
    ))
    return "\n".join(lines)


def _owned_by_other(root: Path, record: dict, who: Identity,
                    reason: str = "") -> CheckoutOwnedByOther:
    error = CheckoutOwnedByOther(_other_message(root, record, who, reason))
    error.owner = record["owner"]
    error.claimed_at = str(record.get("claimed_at") or "")
    error.checkout = str(root)
    return error


def request_claim() -> None:
    """Let the next lease acquisition claim this checkout (`./ya ... --claim-owner`)."""
    global _CLAIM_REQUESTED
    _CLAIM_REQUESTED = True


def claim_requested() -> bool:
    if _CLAIM_REQUESTED:
        return True
    return os.environ.get(STEAL_ENV, "").strip().lower() in ("1", "true", "yes", "on")


def _forget_claim() -> None:
    global _CLAIM_REQUESTED
    _CLAIM_REQUESTED = False


def _now() -> str:
    return time.strftime("%Y-%m-%dT%H:%M:%S%z")


def _write_owner(root: Path, who: Identity, command: str, previous: dict | None) -> dict:
    path = owner_path(root)
    path.parent.mkdir(parents=True, exist_ok=True)
    record = {
        "owner": who.id,
        "label": who.label or "",
        "claimed_at": _now(),
        "claimed_by": command,
        "identity_source": who.source,
        "checkout": str(root),
    }
    temporary = path.with_name(path.name + "." + uuid.uuid4().hex + ".tmp")
    temporary.write_text(json.dumps(record, indent=2) + "\n", encoding="utf-8")
    os.replace(temporary, path)
    _append_owner_log(root, {"at": record["claimed_at"],
                             "from": (previous or {}).get("owner"),
                             "to": record["owner"], "command": command})
    return record


def _append_owner_log(root: Path, entry: dict) -> None:
    path = owner_log_path(root)
    path.parent.mkdir(parents=True, exist_ok=True)
    try:
        lines = path.read_text(encoding="utf-8").splitlines()
    except OSError:
        lines = []
    lines.append(json.dumps(entry))
    lines = lines[-OWNER_LOG_LIMIT:]
    temporary = path.with_name(path.name + "." + uuid.uuid4().hex + ".tmp")
    temporary.write_text("\n".join(lines) + "\n", encoding="utf-8")
    os.replace(temporary, path)


def _preflight(root: Path, command: str, claim_any: bool,
               claim_unowned: bool) -> dict | None:
    """Read-only verdict BEFORE any wait. The write, if any, happens under the kernel lock."""
    if not _ENFORCE_OWNERSHIP:
        return None
    who = identity()
    record, problem = _load_owner(root)
    if problem:
        if claim_any:
            return None
        raise CheckoutOwnerUnknown(_no_owner_message(root, who, problem))
    if record is None:
        if claim_any or claim_unowned:
            return None
        raise CheckoutOwnerUnknown(_no_owner_message(root, who))
    if record["owner"] != who.id and not claim_any:
        raise _owned_by_other(root, record, who)
    return record


def _settle_owner(root: Path, command: str, snapshot: dict | None,
                  claim_any: bool, claim_unowned: bool) -> None:
    """The verdict that counts: re-read and write while holding the kernel lock."""
    if not _ENFORCE_OWNERSHIP:
        return
    who = identity()
    record, problem = _load_owner(root)
    if problem:
        if claim_any:
            _write_owner(root, who, command, None)
            return
        raise CheckoutOwnerUnknown(_no_owner_message(root, who, problem))
    if record is not None and record["owner"] == who.id:
        return
    if record is None:
        if claim_any or claim_unowned:
            _write_owner(root, who, command, None)
            return
        raise CheckoutOwnerUnknown(_no_owner_message(root, who))
    if claim_any:
        if snapshot is None or record["owner"] != snapshot.get("owner"):
            raise _owned_by_other(
                root, record, who,
                "another process claimed this checkout while you waited for the build lock; "
                "it won, this claim did not override it.")
        _write_owner(root, who, command, record)
        return
    raise _owned_by_other(root, record, who)


def _verify_inherited(root: Path) -> None:
    """A child inside its ancestor's transaction: the ancestor holds the lock, so only read."""
    if not _ENFORCE_OWNERSHIP:
        return
    who = identity()
    record, problem = _load_owner(root)
    if problem:
        raise CheckoutOwnerUnknown(_no_owner_message(root, who, problem))
    if record is None:
        raise CheckoutOwnerUnknown(_no_owner_message(root, who))
    if record["owner"] != who.id:
        raise _owned_by_other(root, record, who)


def claim_owner(*, checkout: Path | None = None, command: str = "claim") -> dict:
    """Take this checkout over, unconditionally: no liveness check, no timeout, no TTL.

    The write is serialized by the same kernel lock as a build, so two concurrent claims have
    exactly one winner and the loser is told whose id won instead of silently overwriting it.
    """
    root = (checkout or workspace.CHECKOUT).resolve()
    with held(command, checkout=root, claim="any"):
        return read_owner(root)


def ensure_owner(*, checkout: Path | None = None, command: str = "setup") -> dict | None:
    """`./ya setup`: claim a checkout nobody owns; never take one from another identity."""
    root = (checkout or workspace.CHECKOUT).resolve()
    with held(command, checkout=root, claim="unowned"):
        return read_owner(root)


def check_owner(command: str = "build", *, checkout: Path | None = None) -> dict | None:
    """Read-only refusal for callers that wait before their lease (the build queue is one)."""
    return _preflight((checkout or workspace.CHECKOUT).resolve(), command,
                      claim_requested(), claim_unowned=False)


def held(command: str = "", *, checkout: Path | None = None,
         timeout: float | None = None, claim: str | None = None):
    """Exclusive: configure, build, package. Nothing else may configure or build meanwhile.

    `claim` is "any" (take the checkout over, logging the takeover), "unowned" (claim only when
    nobody owns it: `./ya setup`), or None (regular refusal rules: an owner must already match).
    """
    return _transaction(EXCLUSIVE, command, checkout=checkout, timeout=timeout, claim=claim)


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
                 timeout: float | None, claim: str | None = None) -> Iterator[None]:
    root = (checkout or workspace.CHECKOUT).resolve()
    path = lock_path(root)
    inherited = os.environ.get(LEASE_ENV, "")
    claim_any = claim == "any" or claim_requested()
    claim_unowned = claim == "unowned"
    current = _HELD.get(path)
    if current is not None:
        if mode == EXCLUSIVE and current.mode == SHARED:
            raise _upgrade_refused("in this process", "")
        if claim_any or claim_unowned:
            # We already hold the kernel lock (or an ancestor does), so claiming under it is safe.
            _settle_owner(root, command, _load_owner(root)[0], claim_any, claim_unowned)
            _forget_claim()
        current.depth += 1
        try:
            yield
        finally:
            current.depth -= 1
            if current.depth == 0:
                _HELD.pop(path, None)
                _release(root, current, inherited)
        return

    # Fast refusal BEFORE opening or waiting on the lock: the kernel lock answers "how long",
    # the owner record answers "are you allowed", and waiting cannot change that answer.
    snapshot = _preflight(root, command, claim_any, claim_unowned)
    handle = _open(path)
    token = uuid.uuid4().hex
    deadline = time.monotonic() + (timeout if timeout is not None
                                   else float(os.environ.get(TIMEOUT_ENV, DEFAULT_TIMEOUT)))
    announced = False
    while True:
        if _try_lock(handle, mode == EXCLUSIVE):
            try:
                _settle_owner(root, command, snapshot, claim_any, claim_unowned)
            except BaseException:
                _unlock(handle)
                handle.close()
                raise
            _forget_claim()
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
            _verify_inherited(root)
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
