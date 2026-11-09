"""What XMake says about one target in THIS checkout's configuration.

`xmake show -t <target> --json` is a structured query the build system answers: the artifact
path for the active plat/arch/mode, the libraries it links, the directories it compiles against.
The alternatives that grew beside it were not equivalent -- parsing the TEXT of the same command,
scanning `build/` for the newest binary, "debug first, then newest" -- and each of them answers
"where would the artifact be" instead of "where is the artifact of the configuration this tree is
built as". A stale answer is indistinguishable from a build that never ran.

Answers are CACHED, and the cache key includes the checkout configure generation
(lease). A process absolutely can configure twice: `./ya package --platform web`
configures for wasm, builds, collects, restores, all in one process, and targets is
asked in between. "Nothing reconfigures inside one process" was true only of the
callers that existed when that comment was written; the generation makes the cache
correct for callers that do, including a FAILED query answered before a configure and
re-asked after it.
"""

from __future__ import annotations

import json
import re
from dataclasses import dataclass
from pathlib import Path

from . import lease, workspace

ANSI = re.compile(r"\x1b\[[0-9;]*m")


class TargetQueryError(RuntimeError):
    """The configured graph could not answer for this target."""


@dataclass(frozen=True)
class TargetInfo:
    name: str
    kind: str
    targetfile: Path | None
    linkdirs: tuple[Path, ...]
    includedirs: tuple[Path, ...]
    deps: tuple[str, ...]


# One `xmake show` costs a subprocess and a config load. The cache is a call-count
# optimization, never a second truth: its key includes the configure generation, so any
# completed configure -- in this process or another -- retires every entry answered before it.
_CACHE: dict[tuple[Path, str, int], TargetInfo] = {}
# A checkout that is not configured fails the same way every time. Remembering the failure keeps a
# single `./ya cfg` run from paying a failing `xmake show` per spawned child -- and the
# generation is what lets the answer change once that configure has actually run.
_FAILED: dict[tuple[Path, str, int], str] = {}


def _values(entry: object) -> tuple[str, ...]:
    if not isinstance(entry, list):
        return ()
    return tuple(item["value"] for item in entry
                 if isinstance(item, dict) and isinstance(item.get("value"), str))


def _path(text: str, checkout: Path) -> Path:
    candidate = Path(text)
    return (candidate if candidate.is_absolute() else checkout / candidate).resolve()


def query(name: str, *, checkout: Path | None = None) -> TargetInfo:
    """The target as the ACTIVE configuration describes it. Raises TargetQueryError."""
    root = (checkout or workspace.CHECKOUT).resolve()
    if not root.is_dir():
        failure = f"no checkout at {root}: nothing to query"
        _FAILED[(root, name, lease.generation(root))] = failure
        raise TargetQueryError(failure)
    key = (root, name, lease.generation(root))
    cached = _CACHE.get(key)
    if cached is not None:
        return cached
    if (failure := _FAILED.get(key)) is not None:
        raise TargetQueryError(failure)
    # base_env, not child_env: the SDK selection is one of the callers below, so this query has to
    # answer without it. `xmake show` loads no Vulkan library either.
    completed = workspace.capture_result(["xmake", "show", "-t", name, "--json"], cwd=root,
                                         env=workspace.base_env())
    text = ANSI.sub("", (completed.stdout or "") + (completed.stderr or ""))
    if completed.returncode != 0:
        failure = (f"xmake show -t {name} exited {completed.returncode}: "
                   + (text.strip().splitlines()[-1][:200] if text.strip() else "no output"))
        _FAILED[(root, name, lease.generation(root))] = failure
        raise TargetQueryError(failure)
    start, end = text.find("{"), text.rfind("}")
    if start < 0 or end <= start:
        raise TargetQueryError(f"xmake show -t {name} --json printed no JSON document: "
                               + text.strip()[:200])
    try:
        payload = json.loads(text[start:end + 1])
    except ValueError as error:
        raise TargetQueryError(f"xmake show -t {name} --json is not decodable: {error}") from error
    targetfile = payload.get("targetfile") or ""
    info = TargetInfo(
        name=payload.get("name") or name,
        kind=payload.get("kind") or "",
        targetfile=_path(targetfile, root) if targetfile else None,
        linkdirs=tuple(_path(value, root) for value in _values(payload.get("linkdirs"))),
        includedirs=tuple(_path(value, root) for value in (*_values(payload.get("includedirs")),
                                                           *_values(payload.get("sysincludedirs")))),
        deps=tuple(item["name"] for item in payload.get("deps") or []
                   if isinstance(item, dict) and isinstance(item.get("name"), str)),
    )
    _CACHE[(root, name, key[2])] = info
    return info


def artifact(name: str, *, override: str | Path | None = None, must_exist: bool = True,
             checkout: Path | None = None) -> Path:
    """The artifact of `name` in this configuration, or the explicit override.

    An override is a deliberate pin (a hand-built binary, a packaged copy): it is taken as given,
    which is why it is checked for existence here instead of being silently replaced by the
    graph's answer when the two disagree.
    """
    if override is not None:
        pinned = Path(override).expanduser().resolve()
        if must_exist and not pinned.is_file():
            raise TargetQueryError(f"the named {name} binary does not exist: {pinned}")
        return pinned
    info = query(name, checkout=checkout)
    if info.targetfile is None:
        raise TargetQueryError(f"target {name} has no targetfile in this configuration "
                               f"(kind {info.kind or 'unknown'})")
    if must_exist and not info.targetfile.is_file():
        raise TargetQueryError(f"{name} is not built in this configuration; expected "
                               f"{info.targetfile}. Build it with: ./ya build")
    return info.targetfile
