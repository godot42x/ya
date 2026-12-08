#!/usr/bin/env python3
"""Cross-check the declared module targets against the aggregate's dependency list, and prove that a build
declared without source-model import really leaves the import module out of its graph.

Why this exists instead of a generator: xmake targets *are* the module registry, and the aggregate's list is
the membership record. Both are plain xmake and readable. What nothing proves is that the two agree -- a new
module can be declared in Source.xmake.lua and simply never linked, which builds fine and ships dead weight.

No second source of truth: this reads the same xmake files, and asks xmake itself which targets the
configured build actually carries (the include of Resource/Import is conditional, so a text scan cannot
answer that). Run it from anywhere, or via the gates.
"""

from __future__ import annotations

import re
import subprocess
import sys
from pathlib import Path

from ya_tools.paths import REPO_ROOT  # the one path authority
from ya_tools import launch  # the one place this tooling records a child process

REPO = REPO_ROOT
SOURCE = REPO / "Engine/Source/Source.xmake.lua"
AGGREGATE = REPO / "Engine/YA.xmake.lua"

TARGET = re.compile(r'^target\("([^"]+)"\)', re.MULTILINE)
INCLUDE = re.compile(r'includes\("([^"]+)"\)')
DEP = re.compile(r'"([^"]+)"')

# Targets that are products, shells or tools rather than engine capabilities: the executable, the editor
# module or a tool names them directly, and they are deliberately absent from the capability aggregate.
# Membership is decided by the whole graph, not by this file, so the check below asks every xmake.lua in
# the tree, not just the aggregate.
NON_CAPABILITY = {
    "ya-game-runtime",     # game shell, named by the runtime executable
    "ya-game-editor",      # editor module, loaded by the host
    "ya-resource-import",  # editor-only importers, gated by module kind
    "ya-resource-ktx",     # KTX container reader, an authoring capability like the importers
    "ya-shader-slang",     # build-time compiler, linked by the precompile tool only
}


def declared_targets() -> dict[str, str]:
    """Every target declared by a file reachable from Source.xmake.lua through includes(), transitively.

    Transitive because modules nest (RHI includes Backend/xmake.lua, which declares the backend
    aggregate); a non-recursive walk reported live modules as undeclared.
    """
    found: dict[str, str] = {}
    pending = [SOURCE]
    seen: set[Path] = set()
    while pending:
        script = pending.pop()
        if script in seen or not script.is_file():
            continue
        seen.add(script)
        text = script.read_text(encoding="utf-8")
        for name in TARGET.findall(text):
            found[name] = script.relative_to(REPO).as_posix()
        for match in INCLUDE.finditer(text):
            pending.append((script.parent / match.group(1)).resolve())
    return found


def aggregate_members() -> set[str]:
    """The names `target("ya-engine")` depends on.

    That add_deps list is the membership record: the aggregate used to hold it in a
    `local engine_modules = {` table, and this reader kept looking for the table after
    the list moved inline, so it reported "not found" instead of "the list is empty".
    Reading the target's own call keeps the checker tied to what xmake executes.
    """
    text = AGGREGATE.read_text(encoding="utf-8")
    target = text.find('target("ya-engine")')
    if target < 0:
        sys.exit('check_module_list: target("ya-engine") not found in Engine/YA.xmake.lua')
    call = re.search(r"add_deps\s*\(([^)]*)\)", text[target:], re.S)
    if call is None:
        sys.exit('check_module_list: target("ya-engine") declares no add_deps in Engine/YA.xmake.lua')
    members = set(re.findall(r'"([^"]+)"', call.group(1)))
    # The backend aggregate is pulled in through ya_add_rhi_backend_deps() so the call
    # stays conditional. Read the helper's returned names instead of treating the
    # aggregate's list as complete without it -- that is how ya-rhi-backends was
    # reported as an orphan while it was linked by every engine consumer.
    helper = re.search(r'function ya_rhi_backend_deps\(\)\s*return\s*\{([^}]*)\}', text, re.S)
    if helper:
        members.update(re.findall(r'"([^"]+)"', helper.group(1)))
    return members


def graph_members() -> set[str]:
    """Every target name another xmake.lua names through add_deps/add_links, across the whole tree.

    Only dependency edges count: add_files and add_cxxflags quote strings too, and treating those as
    membership would make this check pass vacuously.
    """
    named: set[str] = set()
    for path in REPO.glob("**/xmake.lua"):
        posix = path.as_posix()
        if "/build/" in posix or "/ThirdParty/" in posix:
            continue
        text = path.read_text(errors="ignore")
        for call in re.finditer(r"add_(?:deps|links)\s*\(([^)]*)\)", text, re.S):
            named.update(re.findall(r'"([^"]+)"', call.group(1)))
    return named


def configured_import_choice() -> str | None:
    """What --ya_import resolved to in this tree, or None when xmake is not configured here."""
    # `xmake lua -c` starts in an empty scope: the configured values live behind core.project.config.
    probe = launch.probe(
        ["xmake", "lua", "-c",
         'import("core.project.config"); config.load(); '
         'print("ya_import=" .. tostring(config.get("ya_import")) .. "|" .. '
         '"ya_target_type=" .. tostring(config.get("ya_target_type")))'],
        cwd=REPO, capture_output=True, text=True)
    if probe.returncode != 0:
        return None
    values = {}
    for token in probe.stdout.strip().split("|"):
        if "=" in token:
            key, value = token.split("=", 1)
            values[key.strip()] = value.strip()
    choice = values.get("ya_import", "auto")
    if choice in ("", "nil") or values.get("ya_target_type", "nil") in ("", "nil"):
        # xmake answered, but this tree has no configuration for these options: guessing
        # "off" here would report every import target as a violation.
        return None
    if choice == "on":
        return "on"
    if choice == "off":
        return "off"
    return "on" if values.get("ya_target_type") == "editor" else "off"


def build_graph_targets() -> set[str] | None:
    """The targets this configuration declares, i.e. the real answer to "is it in the graph".

    `project.targets()` is what xmake itself loaded: a conditional includes() that did not run leaves no
    target, which is exactly the distinction a text scan of the build files cannot make.
    """
    # `xmake show -l targets` renders the targets of the *configured* build. `plotform.targets()` from a
    # standalone lua scope loads the project with default options instead, which silently answers for a
    # different build than the one on disk.
    listed = launch.probe(["xmake", "show", "-l", "targets"], cwd=REPO, capture_output=True, text=True)
    if listed.returncode != 0:
        return None
    return set(re.findall(r"\b(ya-[A-Za-z0-9_-]+)\b", listed.stdout))


def check_import_gate() -> int:
    choice = configured_import_choice()
    if choice is None:
        print("import gate: skipped (xmake is not configured in this tree)")
        return 0
    targets = build_graph_targets()
    if targets is None:
        print("import gate: skipped (xmake could not list targets)")
        return 0
    present = "ya-resource-import" in targets
    if choice == "on" and not present:
        print("IMPORT   --ya_import resolves to on but ya-resource-import is not in the build graph")
        return 1
    if choice == "off" and present:
        print("IMPORT   --ya_import resolves to off but ya-resource-import is still in the build graph")
        return 1
    print(f"import gate: ok (ya_import -> {choice}, ya-resource-import {'present' if present else 'absent'})")
    return 0


def main() -> int:
    declared = declared_targets()
    aggregate = aggregate_members()
    orphans = {name: path for name, path in declared.items()
               if name not in aggregate | graph_members() and name not in NON_CAPABILITY}
    stale = aggregate - set(declared)

    for name, path in sorted(orphans.items()):
        print(f"ORPHAN   {name} (declared in {path}) is in no product's dependency list")
    for name in sorted(stale):
        print(f"STALE    {name} is listed by the aggregate but no included file declares it")
    failed = False
    if orphans or stale:
        print(f"\n{len(orphans)} orphan(s), {len(stale)} stale entr(ies)")
        failed = True
    else:
        print(f"module list: ok ({len(declared)} declared, {len(aggregate)} in the aggregate)")
    if check_import_gate() != 0:
        failed = True
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
