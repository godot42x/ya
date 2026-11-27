"""The per-checkout object cache, and the budget that bounds it.

xmake's `build.ccache` has no size limit and no eviction. Its default root is
`<builddir>/.build_cache`; the only maintenance xmake offers is `clean()`, which deletes
everything. This tree compiles 4-5 GiB of objects per CONFIGURATION (mode, target type, platform,
unity on/off), so an unbounded cache grows by a whole generation every time one of those changes and
then keeps it for ever -- three checkouts reached 76 GiB that way, while their build products were a
few hundred megabytes.

WHERE the cache lives is xmake's own answer, per checkout: `<builddir>/.build_cache`. It is NOT
shared between checkouts, and that is a measured decision, not an oversight:

* a shared directory only pays if keys travel between checkouts. They mostly do not -- 884 of 1020
  translation units in this tree carry an absolute `-I`, which is part of the key, so the same
  source built in two checkouts misses (measured: 14% of TUs could hit, the rest cannot);
* a shared budget is worse than a shared directory: with no cross-checkout hits, one lane's debug
  build evicts another lane's warm release entries for nothing.

What this module owns is therefore just the BUDGET: `YA_CACHE_BUDGET` (default 10 GiB per checkout,
`0` disables the cache), enforced after a successful build by deleting the oldest entries first.
Entries are content-addressed compile products: a deleted entry is only ever a recompile, never a
wrong answer.

The directory is read from the checkout's own xmake.conf when it names one (`ccachedir`, or a
`builddir` other than `build`), because "the directory the build actually fills" is the only thing
worth trimming. `./ya cfg` no longer sets `ccachedir`: a value passed as a flag has to be repeated on
both `xmake f` calls (`xmake f -c` resets the configuration, `ccachedir` included -- verified on
xmake 3.0.8), and the default needs no flag at all.
"""

from __future__ import annotations

import os
import re
import shutil
import sys
import time
from pathlib import Path
from typing import NamedTuple

from ..log import log
from ..paths import REPO_ROOT

BUDGET_ENV = "YA_CACHE_BUDGET"
DEFAULT_BUDGET = 10 * 1024 ** 3
# An entry this young may be read by a build that is still running; deleting it turns a hit into a
# miss mid-compile. Trimming waits instead, and says so when that keeps it over budget.
FRESH_SECONDS = 3600
DIAG_SUFFIX = ".txt"

_UNITS = {"": 1, "K": 1024, "M": 1024 ** 2, "G": 1024 ** 3, "T": 1024 ** 4}
_BUDGET_PATTERN = re.compile(r"^(?P<value>\d+(?:\.\d+)?)\s*(?P<unit>[KMGT]?)$")
_KEY_PATTERN = re.compile(r"^[0-9a-f]{32}$")
_CCACHEDIR_PATTERN = re.compile(r'ccachedir\s*=\s*"([^"]*)"')
_BUILDDIR_PATTERN = re.compile(r'builddir\s*=\s*"([^"]*)"')


class Entry(NamedTuple):
    path: Path
    mtime: float
    size: int


class Trim(NamedTuple):
    freed: int
    deleted: int
    kept: int
    fresh_skipped: int


def _configured(checkout: Path, pattern: re.Pattern[str]) -> str | None:
    """The value this checkout's xmake.conf names for one key, or None when it names none."""
    for conf in sorted((checkout / ".xmake").glob("*/*/xmake.conf")):
        try:
            text = conf.read_text(encoding="utf-8", errors="replace")
        except OSError:
            continue
        match = pattern.search(text)
        if match:
            return match.group(1)
    return None


def cache_dir(checkout: Path = REPO_ROOT) -> Path:
    """The directory THIS checkout's builds fill.

    Read from the checkout rather than assumed: a configure may point `ccachedir` elsewhere, and a
    linked checkout may use a builddir other than `build`. Trimming the wrong directory would look
    like a budget that never applies.
    """
    explicit = _configured(checkout, _CCACHEDIR_PATTERN)
    if explicit:
        return Path(explicit)
    builddir = _configured(checkout, _BUILDDIR_PATTERN) or "build"
    root = Path(builddir)
    return (root if root.is_absolute() else checkout / root) / ".build_cache"


def human(count: int) -> str:
    for unit, scale in (("TiB", _UNITS["T"]), ("GiB", _UNITS["G"]), ("MiB", _UNITS["M"]), ("KiB", _UNITS["K"])):
        if count >= scale:
            return f"{count / scale:.1f} {unit}"
    return f"{count} B"


def parse_budget(text: str) -> int:
    """`10G`, `512M`, `1.5G`, `0` -> bytes. Anything else is refused, not guessed."""
    stripped = re.sub(r"(?:IB|B)$", "", text.strip().upper())
    match = _BUDGET_PATTERN.match(stripped)
    if not match:
        raise ValueError(f"not a size: {text!r} (use e.g. 10G, 512M, 0)")
    return int(float(match.group("value")) * _UNITS[match.group("unit")])


def budget_bytes(environ: dict[str, str] | None = None) -> int:
    env = os.environ if environ is None else environ
    text = env.get(BUDGET_ENV, "").strip()
    return parse_budget(text) if text else DEFAULT_BUDGET


def entry_files(directory: Path) -> list[Entry]:
    """Every cached object, unordered. Only 32-hex keys count: the shard layout is xmake's, and a
    directory that does not look like it must yield nothing rather than have us delete its files."""
    entries: list[Entry] = []
    try:
        shards = [item for item in os.scandir(directory) if item.is_dir()]
    except OSError:
        return entries
    for shard in shards:
        try:
            items = list(os.scandir(shard.path))
        except OSError:
            continue
        for item in items:
            if not item.is_file() or not _KEY_PATTERN.match(item.name):
                continue
            try:
                stat = item.stat()
            except OSError:
                continue
            entries.append(Entry(Path(item.path), stat.st_mtime, stat.st_size))
    return entries


def measure(directory: Path) -> tuple[int, int]:
    entries = entry_files(directory)
    return sum(entry.size for entry in entries), len(entries)


def trim(directory: Path, budget: int, *, dry_run: bool = False,
         now: float | None = None, fresh_seconds: int = FRESH_SECONDS) -> Trim:
    """Delete the oldest objects until the cache fits `budget`; never touch a fresh one.

    Newest-first accumulation is what "keep the current generation" means here: the entries a
    running configuration needs were written while it compiled, so they are the last to go.
    """
    entries = sorted(entry_files(directory), key=lambda entry: entry.mtime, reverse=True)
    total = sum(entry.size for entry in entries)
    if total <= budget:
        return Trim(0, 0, total, 0)
    clock = time.time() if now is None else now
    # Fill the budget from the NEWEST end; everything past that point is a delete candidate. Walking
    # the list once and deleting while "over budget" would delete the newest objects first.
    kept = 0
    cut = len(entries)
    for position, entry in enumerate(entries):
        if kept + entry.size > budget:
            cut = position
            break
        kept += entry.size
    freed = deleted = skipped = 0
    for entry in entries[cut:]:
        if clock - entry.mtime < fresh_seconds:
            skipped += 1
            kept += entry.size
            continue
        if not dry_run:
            entry.path.unlink(missing_ok=True)
            entry.path.with_name(entry.path.name + DIAG_SUFFIX).unlink(missing_ok=True)
        freed += entry.size
        deleted += 1
    return Trim(freed, deleted, kept, skipped)


def clear(directory: Path) -> int:
    """Delete one cache and report the bytes it held. The next build recompiles."""
    held, _ = measure(directory)
    shutil.rmtree(directory, ignore_errors=True)
    return held


def enforce_budget(checkout: Path = REPO_ROOT, stream=sys.stderr) -> Trim | None:
    """After a successful build: keep THIS checkout's cache under budget, and say what happened.

    Silent while it fits, because a build that prints nothing surprising is the normal case. Runs
    outside the checkout lease: trimming is not a build step and must not queue a configure.
    """
    limit = budget_bytes()
    if limit <= 0:
        return None
    root = cache_dir(checkout)
    total, count = measure(root)
    if total <= limit:
        return None
    result = trim(root, limit)
    log("ya cache", f"{root}: {human(total)} -> {human(result.kept)} "
        f"(budget {human(limit)}, removed {result.deleted}/{count} objects, "
        f"{human(result.freed)} freed)", file=stream)
    if result.kept > limit:
        log("ya cache", f"still over budget: {result.fresh_skipped} object(s) are newer than "
                        f"{FRESH_SECONDS // 60} min and were kept; trim again later", file=stream)
    return result


def status_text(checkout: Path = REPO_ROOT) -> str:
    root = cache_dir(checkout)
    total, count = measure(root)
    limit = budget_bytes()
    lines = [f"checkout: {checkout}", f"object cache: {root}"]
    if not root.exists():
        lines.append("  (not created yet: the next build fills it)")
    lines.append(f"  size: {human(total)} in {count} objects")
    if limit <= 0:
        lines.append("  budget: caching disabled (YA_CACHE_BUDGET=0)")
    else:
        state = "over budget" if total > limit else "within budget"
        lines.append(f"  budget: {human(limit)} ({state}; trim keeps the newest objects)")
    if 0 < limit < total:
        lines.append("  next: ./ya cache trim   (or it happens after the next successful build)")
    return "\n".join(lines)
