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


def _from_text(text: str) -> dict | None:
    """The text report XMake prints for `show -t`, reduced to the fields query() uses."""
    found: dict[str, str] = {}
    for line in text.splitlines():
        match = re.match(r"^\s*(kind|targetfile|name):\s*(.+?)\s*$", line)
        if match:
            found.setdefault(match.group(1), match.group(2))
    return found or None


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
    payload = None
    if 0 <= start < end:
        try:
            payload = json.loads(text[start:end + 1])
        except ValueError:
            payload = None
    if payload is None:
        # XMake only emits JSON for `-l`, not for `-t`: 3.0.2 prints the same
        # text report it always did. The two fields this module actually needs
        # (kind, targetfile) are single `key: value` lines there, so read those
        # instead of failing the build over a formatting difference.
        payload = _from_text(text)
        if payload is None:
            raise TargetQueryError(f"xmake show -t {name} printed no recognisable report: "
                                   + text.strip()[:200])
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


def _proofs_for(root: Path, name: str) -> list[dict]:
    """Every proof of `name` this checkout holds, one per configuration that built it.

    Reading a proof needs no configure: each record names the config it describes. That is
    why this walks the proof directory instead of asking the build graph -- a question
    about file content must not depend on a configure having run.
    """
    from . import proof as proof_module

    directory = root / proof_module.PROOF_ROOT
    if not directory.is_dir():
        return []
    recorded: list[dict] = []
    for candidate in sorted(directory.glob("*/" + name + ".json")):
        try:
            recorded.append(json.loads(candidate.read_text(encoding="utf-8")))
        except (OSError, ValueError):
            continue
    return recorded


def artifacts_outside_proof(name: str, *, checkout: Path | None = None) -> list[tuple[str, Path]]:
    """Artifacts of `name` on disk that no longer match the build that signed them.

    The build proof (Script/ya_tools/build/proof.py) is the single authority for "this
    config, these inputs, built successfully": it records a content sha256 per artifact.
    Comparing those recorded digests with the files on disk answers the question a
    timestamp cannot -- an incremental build legitimately leaves libraries at different
    mtimes, so "older than a sibling" is noise, while "differs from what the proof
    recorded" means the file was replaced, truncated or built by another configuration.

    A target with no proof is not reported here: "never built in this configuration" is a
    different answer, and `artifact` already raises it with the command to fix it.
    """
    from . import proof as proof_module

    root = checkout or workspace.CHECKOUT
    # Which configuration this checkout is built as comes from the configured graph, the
    # same answer the launch itself uses. Proofs of other configurations record artifacts
    # under other directories; judging those would report every debug library as a
    # mismatch while the release tree is healthy.
    info = query(name, checkout=root)
    if info.targetfile is None:
        return []
    configuration = info.targetfile.parent
    differing: list[tuple[str, Path]] = []
    for recorded in _proofs_for(root, name):
        for entry in recorded.get("artifacts") or []:
            relative = entry.get("artifact")
            expected = entry.get("sha256")
            target = entry.get("target")
            if not isinstance(relative, str) or not isinstance(expected, str):
                continue
            path = root / relative
            if path.parent != configuration:
                continue
            if not path.is_file():
                differing.append((str(target or relative), path))
                continue
            if proof_module.file_sha256(path) != expected:
                differing.append((str(target or relative), path))
    return differing


