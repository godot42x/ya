#!/usr/bin/env python3
"""Build proof: the single authority for "this config, these inputs, built successfully".

Why this module exists
--------------------
Freshness cannot be inferred from mtimes. A rebuilt shared library leaves the exe untouched; a
regenerated header rewrites its mtime with identical content; a same-length edit can keep the size and
the mtime. The only fact that answers "is this artifact the product of these inputs in this config" is
the BUILD SYSTEM saying it just built them successfully. So the build wrapper records that fact, and the
gate reads it. This module is the one place that reads the graph, classifies inputs vs generated
outputs, hashes content and stores/checks proofs -- both the wrapper and the gate import it, so there is
no second fingerprint or graph implementation.

Inputs vs generated outputs
---------------------------
* INPUTS are what a build must not change under itself: closure sourcefiles/headerfiles that are not
  generated, every xmake.lua (build definitions), every Slang source, the plugin sources, and the
  canonical config text. They are fingerprinted BEFORE and AFTER the build; a difference means the
  success does not describe any stable input set, so no proof is written.
* GENERATED OUTPUTS (Engine/Shader/Slang/Generated/**) legitimately change during a build, so they are
  NOT part of the before/after invariant. They are hashed AFTER a successful build and recorded; the
  gate re-checks them. A generated header that appears in headerfiles() is classified as an output and
  is never counted twice.

What a proof covers
-------------------
One proof per ROOT target (e.g. ya-runtime, HelloMaterial, ya-game-editor), covering that root whole
dependency closure: every closure artifact content hash, not just the root own file. A successful
incremental build of the root refreshes that proof entirely; if only a dependency library is rebuilt
elsewhere, the old root proof no longer matches and the honest answer is "rebuild the root".

An artifact is a BUNDLE, not one file. A link can write several files for one target, and on wasm it
always does: targetfile names the .html page, while the .js loader and the .wasm code are its
siblings. Recording only targetfile would let an edit to the .wasm pass a proof about the page --
and a time-based check beside it would pass too, because a rewrite that preserves the mtime is
invisible to one and a copied/restored file is invisible to the other. So required_side_products()
derives the required set from the platform and the targetfile format (wasm binary: .html -> .js and
.wasm, .js -> .wasm, .wasm -> nothing; native and archive targets: nothing), snapshot() fingerprints
each member, and verify() re-derives the set, then checks existence and content of every member. An
incomplete bundle is not attestable, exactly like a missing targetfile.

Metadata is a cache, never evidence: digests are content sha256. The in-process cache keyed by
(size, mtime_ns) only avoids hashing the same file twice in one pass; it is never persisted, because a
same-mtime content change must still be STALE.
"""
from __future__ import annotations

import hashlib
import json
import os
import subprocess
import tempfile
from dataclasses import dataclass, field
from pathlib import Path, PurePosixPath
from ya_tools import launch  # the one place this tooling records a child process

SCHEMA = 2
MARKER = "YAPROOF|"
PROOF_ROOT = "build/.build-proofs"
GENERATED_PREFIXES = ("Engine/Shader/Slang/Generated/",)
OUTPUT_DIRS = ("Engine/Shader/Slang/Generated",)
# Directories that hold OUTPUT, never a build definition: the build tree, the git database, and
# the runtime own save area. Engine/Saved is where a run writes logs, screenshots and -- the case
# that made this list necessary -- temporary copies of a project for an isolated campaign, each
# with its own xmake.lua. Scanning those as build definitions makes a proof stale for an output
# the build produced, which is the opposite of what a proof is for.
OUTPUT_EXCLUDES = ("build/", ".git/", "Engine/Saved/")
INPUT_SUFFIXES = (".h", ".hpp", ".hxx", ".inl", ".c", ".cc", ".cpp", ".cxx", ".m", ".mm", ".slang")
GRAPH_LUA = "\n".join([
    'import("core.project.config")',
    'import("core.project.project")',
    "-- config.load() is not optional: without it the project is the DEFAULT graph (mode nil, targetfile",
    "-- without the <mode> segment, a different and smaller closure), not the one this tree is built as.",
    "config.load()",
    'print("YAPROOF|config|" .. tostring(config.get("plat")) .. "|" .. tostring(config.get("arch"))',
    '      .. "|" .. tostring(config.get("mode")))',
    "-- EVERY project target, not just one closure: the gate needs proofs for dynamic roots",
    "-- (HelloMaterial, ya-game-editor) too, and it must not invent its own target list.",
    "-- project.targets() is a name->target MAP, so pairs() (ipairs would silently yield none).",
    "local count = 0",
    "for name, t in pairs(project.targets()) do",
    "    count = count + 1",
    '    print("YAPROOF|target|" .. name .. "|" .. tostring(t:filename() or "") .. "|" .. tostring(t:targetfile() or "") .. "|" .. tostring(t:kind() or ""))',
    '    for _, f in ipairs(t:sourcefiles() or {}) do print("YAPROOF|src|" .. name .. "|" .. tostring(f)) end',
    '    for _, f in ipairs(t:headerfiles() or {}) do print("YAPROOF|hdr|" .. name .. "|" .. tostring(f)) end',
    '    for _, d in ipairs(t:orderdeps() or {}) do print("YAPROOF|edge|" .. name .. "|" .. tostring(d:name())) end',
    "-- What a target says it emits BESIDE its targetfile, as filename SUFFIXES (a preloaded .data, for",
    "-- instance). The target that creates the side product is the one that declares it; a suffix the graph",
    "-- does not carry is not required, so a native build never asks for a wasm-only artefact.",
    '    local suffixes = t:values("ya_bundle_suffixes")',
    '    if suffixes ~= nil then',
    '        local joined = type(suffixes) == "table" and table.concat(suffixes, ",") or tostring(suffixes)',
    '        print("YAPROOF|outputs|" .. name .. "|" .. joined)',
    '    end',
    "end",
    'print("YAPROOF|done|" .. tostring(count))',
])


@dataclass
class Target:
    name: str
    filename: str = ""
    targetfile: str = ""
    kind: str = ""
    inputs: list[str] = field(default_factory=list)
    deps: list[str] = field(default_factory=list)
    # Suffixes the target declares it writes beside targetfile ("ya_bundle_suffixes"). Platform-gated by the
    # declaration itself: only the configure that creates the side product carries the value.
    outputs: list[str] = field(default_factory=list)


ARTIFACT_KINDS = ("binary", "shared", "static", "object")

# What a link writes BESIDE its targetfile, keyed by the extension the targetfile names. A wasm
# binary is a bundle, not one file: emcc hands the browser a page, a .js loader and the .wasm code,
# and targetfile names exactly one of the three. What is REQUIRED follows from the platform and the
# format, not from what happens to sit on disk -- otherwise a deleted side product would look like
# "this build never had one" and a proof of the page would stand in for the whole artefact.
EMCC_BUNDLE = {".html": (".js", ".wasm"), ".js": (".wasm",)}


def required_side_products(target: "Target", active: dict[str, str]) -> list[str]:
    """Root-relative files the link must have produced beside targetfile, for this platform.

    A native binary has no side products at all: requiring a .wasm there would fail every host target,
    which is a false alarm about the platform rather than a finding. A non-binary target (archive)
    has none either -- its whole output is the file targetfile names.
    """
    if (active.get("plat") or "") != "wasm" or target.kind != "binary":
        return []
    raw = target.targetfile.replace("\\", "/")
    suffix = PurePosixPath(raw).suffix
    stem = raw[: -len(suffix)]
    required = [stem + extra for extra in EMCC_BUNDLE.get(suffix, ())]
    # What the target DECLARED it writes beside targetfile. A suffix is a filename tail, not a path: an
    # absolute path or one with a separator is a build-definition mistake, and refusing it here is better than
    # hashing some unrelated file.
    for declared in target.outputs:
        if not declared.startswith(".") or "/" in declared or "\\" in declared:
            raise ValueError("target " + target.name + " declares an invalid bundle suffix: " + declared)
        member = stem + declared
        if member not in required:
            required.append(member)
    return required


def requires_artifact(target: "Target") -> bool:
    """Whether this target must have a file on disk.

    A phony or header-only target has no artifact by design, so requiring one would be a false alarm;
    a binary/shared/static/object target without its file is a MISSING artifact and must never be
    signed as ok. The distinction comes from the build system kind, not from guessing at filenames.
    """
    return bool(target.targetfile) and target.kind in ARTIFACT_KINDS


def parse_graph(text: str) -> tuple[dict[str, Target], dict[str, str], int, str]:
    """Parse the YAPROOF| lines: (targets, active config, announced count, error)."""
    targets: dict[str, Target] = {}
    active: dict[str, str] = {}
    announced = -1
    error = ""
    for line in text.splitlines():
        if not line.startswith(MARKER):
            continue
        parts = line[len(MARKER):].split("|")
        if not parts:
            continue
        kind = parts[0]
        if kind == "error":
            error = parts[1] if len(parts) > 1 else "build graph unavailable"
        elif kind == "config" and len(parts) >= 4:
            active = {"plat": parts[1], "arch": parts[2], "mode": parts[3]}
        elif kind == "done" and len(parts) >= 2:
            announced = int(parts[1]) if parts[1].isdigit() else -1
        elif kind == "target" and len(parts) >= 4:
            targets[parts[1]] = Target(parts[1], parts[2], parts[3],
                                       parts[4] if len(parts) > 4 else "")
        elif kind in ("src", "hdr") and len(parts) >= 3:
            entry = targets.get(parts[1])
            if entry is not None:
                entry.inputs.append(parts[2])
        elif kind == "edge" and len(parts) >= 3:
            entry = targets.get(parts[1])
            if entry is not None:
                entry.deps.append(parts[2])
        elif kind == "outputs" and len(parts) >= 3:
            entry = targets.get(parts[1])
            if entry is not None:
                entry.outputs.extend(suffix for suffix in parts[2].split(",") if suffix)
    return targets, active, announced, error


def read_graph(root: Path) -> tuple[dict[str, Target], dict[str, str], str]:
    """One xmake Lua call for the ACTIVE config graph, with completeness checks."""
    with tempfile.TemporaryDirectory(prefix="ya-proof-graph-") as temporary:
        script = Path(temporary) / "graph.lua"
        script.write_text(GRAPH_LUA, encoding="utf-8")
        try:
            completed = launch.run(["xmake", "l", str(script)], cwd=root, capture_output=True,
                                       text=True, timeout=180)
        except (OSError, subprocess.TimeoutExpired) as error:
            return {}, {}, "cannot run xmake to read the build graph: " + str(error)
    text = completed.stdout + completed.stderr
    if completed.returncode != 0:
        tail = text.strip().splitlines()[-1:] or ["no output"]
        return {}, {}, ("xmake failed to read the build graph (exit " + str(completed.returncode)
                        + "): " + tail[0][:160])
    targets, active, announced, error = parse_graph(text)
    if error:
        return targets, active, error
    if not active:
        return targets, active, "the graph probe printed no active config (plat/arch/mode)"
    if announced < 0:
        return targets, active, "the graph probe printed no completion marker (truncated output?)"
    if announced != len(targets):
        return targets, active, ("truncated graph: announced " + str(announced) + " targets but "
                                 + str(len(targets)) + " arrived")
    if not targets:
        return targets, active, "xmake returned no targets (is the project configured? run ./ya cfg)"
    return targets, active, ""


def closure(targets: dict[str, Target], root_name: str) -> list[str]:
    """The root plus everything it links, breadth-first, deterministic order."""
    order: list[str] = []
    seen: set[str] = set()
    queue = [root_name]
    while queue:
        name = queue.pop(0)
        if name in seen or name not in targets:
            continue
        seen.add(name)
        order.append(name)
        queue.extend(targets[name].deps)
    return order


def is_generated(relative: str) -> bool:
    return any(relative.startswith(prefix) for prefix in GENERATED_PREFIXES)


def _walk(root: Path, directory: str, suffixes: tuple[str, ...] = (),
          names: tuple[str, ...] = (), endings: tuple[str, ...] = (),
          skip_output: bool = False) -> list[str]:
    """Files under `directory` selected by SUFFIX, by exact NAME, or by name ENDING.

    All three are needed and must stay separate: matching "xmake.lua" through `path.suffix` compares
    against ".lua" and silently matches nothing, and this tree also carries "<prefix>.xmake.lua" files
    (Engine/YA.xmake.lua, Engine/Source/Source.xmake.lua), which no exact-name match would find.
    """
    base = root / directory
    if not base.is_dir():
        return []
    found: list[str] = []
    for path in base.rglob("*"):
        if not path.is_file():
            continue
        relative = path.relative_to(root).as_posix()
        if skip_output and any(relative.startswith(prefix) for prefix in OUTPUT_EXCLUDES):
            continue
        if suffixes or names or endings:
            selected = bool((suffixes and path.suffix in suffixes)
                            or (names and path.name in names)
                            or (endings and path.name.endswith(endings)))
        else:
            selected = True
        if selected:
            found.append(relative)
    return found


def input_paths(root: Path, targets: dict[str, Target], root_name: str) -> list[str]:
    """The conservative INPUT superset. Over-approximating costs an extra incremental build;
    under-approximating would be a false green."""
    names = closure(targets, root_name)
    paths: set[str] = set()
    for name in names:
        for raw in targets[name].inputs:
            if is_generated(raw):
                continue
            if (root / raw).is_file():
                paths.add(raw)
    # Build definitions: every xmake.lua in the tree (root, Engine/YA.xmake.lua, Source.xmake.lua, ...),
    # never one under an output area: a project copied into Engine/Saved by a running instance carries
    # its own xmake.lua, and treating it as a build definition of THIS checkout reported a proof as
    # inputs-changed for a file the build itself produced.
    for relative in _walk(root, ".", names=("xmake.lua",), endings=(".xmake.lua",),
                          skip_output=True):
        paths.add(relative)
    # xmake module scripts (job rules, toolchain helpers) and any other .lua build script.
    for relative in _walk(root, "xmake", suffixes=(".lua",)):
        paths.add(relative)
    # Shader sources AND the generators/build scripts that produce them.
    for relative in _walk(root, "Engine/Shader", suffixes=(".slang", ".lua", ".py")):
        if not is_generated(relative):
            paths.add(relative)
    # Code generators outside Engine/Shader that a build step may run.
    for relative in _walk(root, "Script", suffixes=(".py", ".lua")):
        paths.add(relative)
    # The automated verification that used to live under Script/ moved to Engine/Test/Integration.
    # It is still part of the conservative superset this digest compares (a script that drives a build
    # or a capture is an input by the old rule), so the scan follows it instead of silently dropping it.
    for relative in _walk(root, "Engine/Test/Integration", suffixes=(".py", ".mjs"),
                          skip_output=True):
        paths.add(relative)
    for relative in _walk(root, "Engine/Plugins", suffixes=INPUT_SUFFIXES):
        paths.add(relative)
    return sorted(paths)


def generated_paths(root: Path, targets: dict[str, Target], root_name: str) -> list[str]:
    """Generated outputs: EVERY file under the generator output dirs, whatever its suffix.

    The suffix table describes inputs; outputs are whatever the generator writes (.h, .json, .spv,
    .stamp, ...). Enumerating the directory is the honest definition, and it is also what lets verify()
    notice an ADDED or REMOVED file instead of only re-hashing the ones the proof already lists.
    """
    paths: set[str] = set()
    for directory in OUTPUT_DIRS:
        for relative in _walk(root, directory):
            paths.add(relative)
    for name in closure(targets, root_name):
        for raw in targets[name].inputs:
            if is_generated(raw) and (root / raw).is_file():
                paths.add(raw)
    return sorted(paths)


def file_sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with open(path, "rb") as handle:
        for block in iter(lambda: handle.read(1 << 20), b""):
            digest.update(block)
    return digest.hexdigest()


def digest_of(root: Path, relatives: list[str], cache: dict | None = None) -> str:
    """Content digest over (relative path, content sha256) pairs, sorted.

    `cache` is an in-process memo keyed by (path, size, mtime_ns); it only avoids re-reading the same
    file twice in one pass and is never persisted, so a same-mtime content change is still STALE.
    """
    digest = hashlib.sha256()
    for relative in relatives:
        path = root / relative
        key = None
        if cache is not None:
            try:
                stat = path.stat()
                key = (str(path), stat.st_size, stat.st_mtime_ns)
            except OSError:
                key = None
            if key is not None and key in cache:
                digest.update((relative + "\0" + cache[key] + "\n").encode())
                continue
        if not path.is_file():
            digest.update((relative + "\0MISSING\n").encode())
            continue
        sha = file_sha256(path)
        if cache is not None and key is not None:
            cache[key] = sha
        digest.update((relative + "\0" + sha + "\n").encode())
    return digest.hexdigest()


def config_text(active: dict[str, str]) -> str:
    return "\n".join(k + "=" + (active.get(k) or "") for k in sorted(active))


def proof_dir(root: Path, active: dict[str, str]) -> Path:
    tag = "-".join(active.get(k) or "default" for k in ("plat", "arch", "mode"))
    return root / PROOF_ROOT / tag


def proof_path(root: Path, active: dict[str, str], target: str) -> Path:
    return proof_dir(root, active) / (target + ".json")


def remove_proof(root: Path, active: dict[str, str], target: str) -> None:
    proof_path(root, active, target).unlink(missing_ok=True)


def snapshot(root: Path, targets: dict[str, Target], active: dict[str, str], root_name: str,
             cache: dict | None = None) -> dict:
    """Everything a proof attests: input digest, generated outputs, whole closure artifacts."""
    names = closure(targets, root_name)
    artifacts = []
    missing: list[str] = []
    for name in names:
        entry = targets.get(name)
        if entry is None or not requires_artifact(entry):
            continue
        path = root / entry.targetfile
        if not path.is_file():
            # A native target whose file is absent is NOT attestable. Recording a placeholder here
            # used to make verify() compare "MISSING" to "MISSING" and sign a missing library as ok.
            missing.append(name + " (" + entry.targetfile + ")")
            continue
        bundle = []
        for relative in required_side_products(entry, active):
            side = root / relative
            if not side.is_file():
                # Same rule as the targetfile: an incomplete bundle is not attestable, so the build
                # that lost a .wasm cannot be signed off on the strength of its .html page.
                missing.append(name + " (" + relative + ")")
                continue
            bundle.append({"path": relative, "sha256": file_sha256(side),
                           "size": side.stat().st_size})
        artifacts.append({"target": name, "artifact": entry.targetfile,
                          "sha256": file_sha256(path), "size": path.stat().st_size,
                          "bundle": bundle})
    generated = []
    for relative in generated_paths(root, targets, root_name):
        generated.append({"path": relative, "sha256": file_sha256(root / relative)})
    inputs = input_paths(root, targets, root_name)
    return {
        "schema": SCHEMA,
        "root": root_name,
        "config": dict(active),
        "config_digest": hashlib.sha256(config_text(active).encode()).hexdigest(),
        "inputs": {"digest": digest_of(root, inputs, cache), "count": len(inputs)},
        "generated": generated,
        "artifacts": artifacts,
        "missing": missing,
    }


def write_proof(root: Path, active: dict[str, str], data: dict) -> Path:
    path = proof_path(root, active, data["root"])
    path.parent.mkdir(parents=True, exist_ok=True)
    temporary = path.with_suffix(".json.tmp")
    temporary.write_text(json.dumps(data, indent=1, sort_keys=True), encoding="utf-8")
    os.replace(temporary, path)
    return path


def read_proof(root: Path, active: dict[str, str], target: str) -> dict | None:
    path = proof_path(root, active, target)
    if not path.is_file():
        return None
    try:
        return json.loads(path.read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return None


def record(root: Path, targets: dict[str, Target], active: dict[str, str], root_names: list[str],
           builder, graph_provider=None) -> tuple[int, str]:
    """Run the builder; write proofs only for a success whose INPUT SELECTION did not move under it.

    The old proofs are invalidated BEFORE the builder runs, not after it fails: a build can be killed or
    raise, and in both cases a proof from an earlier build must not survive.

    `graph_provider` re-reads the build graph; it must be the real one in production. A file added or
    removed while the build ran does not change any file content, so a digest-only before/after check
    cannot see it -- XMake froze its compile graph at configure time and the new file is simply not in
    the recorded set. Comparing the SELECTION (membership) from a fresh graph is what catches it, and a
    graph that cannot be re-read is not evidence either.
    """
    provider = graph_provider or (lambda: (targets, active, ""))
    for name in root_names:
        remove_proof(root, active, name)
    try:
        first = provider()
        if first[2]:
            return builder(), "build graph unavailable: " + first[2]
        g0_targets, g0_active, _ = first
        before_paths = {name: input_paths(root, g0_targets, name) for name in root_names}
        before = {name: digest_of(root, before_paths[name]) for name in root_names}
        code = builder()
        second = provider()
        if second[2]:
            return code, "build graph unavailable after the build: " + second[2]
        g1_targets, g1_active, _ = second
        after_paths = {name: input_paths(root, g1_targets, name) for name in root_names}
        after = {name: digest_of(root, after_paths[name]) for name in root_names}
    except BaseException:
        # Already invalidated above: an interrupted build leaves no proof behind.
        raise
    if code != 0:
        return code, "failed"
    if dict(g0_active) != dict(g1_active):
        return code, ("config changed during the build: " + str(g0_active) + " -> " + str(g1_active))
    missing_roots = [name for name in root_names if name not in g1_targets]
    if missing_roots:
        return code, "roots vanished from the build graph: " + ", ".join(missing_roots)
    for name in root_names:
        if before_paths[name] != after_paths[name]:
            added = sorted(set(after_paths[name]) - set(before_paths[name]))[:3]
            removed = sorted(set(before_paths[name]) - set(after_paths[name]))[:3]
            return code, ("input SELECTION changed during the build of " + name
                          + ": added " + str(added) + " removed " + str(removed))
    if before != after:
        return code, "inputs changed during the build"
    # A successful exit is not enough: every native target in the closure must actually have its file.
    snapshots = {name: snapshot(root, targets, active, name) for name in root_names}
    problems = [name + " -> " + item
                for name, data in snapshots.items() for item in data["missing"]]
    if problems:
        return code, "attestation failed: missing artifact " + "; ".join(problems[:3])
    for name in root_names:
        write_proof(root, active, snapshots[name])
    return code, "ok"


def verify(root: Path, targets: dict[str, Target], active: dict[str, str], required: list[str],
           cache: dict | None = None) -> tuple[str, str]:
    """(status, reason): ok | no-proof | config-mismatch | inputs-changed | artifact-changed."""
    for name in required:
        data = read_proof(root, active, name)
        if data is None:
            return "no-proof", "no build proof for " + name + " in " + proof_dir(root, active).name
        if data.get("schema") != SCHEMA:
            return "no-proof", "proof for " + name + " has an unknown schema"
        if data.get("config") != dict(active):
            return "config-mismatch", ("proof for " + name + " was built for "
                                        + str(data.get("config")) + ", active is " + str(active) + ")")
        expected_inputs = digest_of(root, input_paths(root, targets, name), cache)
        if data.get("inputs", {}).get("digest") != expected_inputs:
            return "inputs-changed", "inputs changed since the successful build of " + name
        recorded = {entry["path"] for entry in data.get("generated", [])}
        current = set(generated_paths(root, targets, name))
        if recorded != current:
            added = sorted(current - recorded)[:3]
            removed = sorted(recorded - current)[:3]
            return "artifact-changed", ("generated output SET changed: added " + str(added)
                                        + " removed " + str(removed))
        for entry in data.get("generated", []):
            path = root / entry["path"]
            actual = file_sha256(path) if path.is_file() else "MISSING"
            if actual != entry["sha256"]:
                return "artifact-changed", ("generated output differs from the proof: "
                                             + entry["path"])
        attested = set()
        for entry in data.get("artifacts", []):
            if entry.get("sha256") == "MISSING":
                return "artifact-missing", ("the proof records a missing artifact for "
                                            + entry["target"] + ")")
            path = root / entry["artifact"]
            if not path.is_file():
                return "artifact-missing", ("artifact of " + entry["target"] + " is gone: "
                                            + entry["artifact"])
            attested.add(entry["target"])
            if file_sha256(path) != entry["sha256"]:
                return "artifact-changed", ("artifact of " + entry["target"]
                                             + " differs from the proof: " + entry["artifact"])
            # The rest of the output bundle. Required from the CURRENT graph and config, so a target
            # whose format now implies more (or fewer) side products cannot keep the old set; then
            # each one is checked for existence and content. Content, not mtime: a .wasm edited with
            # its timestamp preserved is exactly the case a time-based guard cannot see.
            member = targets.get(entry["target"])
            required = required_side_products(member, active) if member is not None else []
            recorded = [item["path"] for item in entry.get("bundle", [])]
            if sorted(required) != sorted(recorded):
                return "artifact-changed", ("required output bundle of " + entry["target"]
                                             + " changed: recorded " + str(recorded)
                                             + ", now " + str(required))
            for item in entry.get("bundle", []):
                side = root / item["path"]
                if not side.is_file():
                    return "artifact-missing", ("side product of " + entry["target"]
                                                + " is gone: " + item["path"])
                if file_sha256(side) != item["sha256"]:
                    return "artifact-changed", ("side product of " + entry["target"]
                                                + " differs from the proof: " + item["path"])
        for member in closure(targets, name):
            entry = targets.get(member)
            if entry is None or not requires_artifact(entry):
                continue
            if member not in attested:
                return "artifact-missing", ("the proof does not attest the artifact of " + member)
    return "ok", ""
