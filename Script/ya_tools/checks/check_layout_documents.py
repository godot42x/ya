#!/usr/bin/env python3
"""Keep the shipped editor layouts machine independent, panel-bearing and consistent.

A shipped layout is content: nothing type-checks it, and a broken one degrades every
editor session to "no layout" without an error. Three failures have bitten before, so
this gate looks for exactly them:

1. machine state inside a shipped document -- an absolute path (a document key pinned
   to one specific project), a monitor name, or a window geometry that only one screen
   can honour. The shipped arrangement must describe the arrangement, not the machine;
2. a document that places no panel -- it parses, so the loader accepts it, and the
   editor opens with empty docks;
3. a document that disagrees with itself -- a tree leaf with no dock space record (an
   empty dock nobody arranged), a dock space record with no leaf (silently dropped), or
   one panel in two places (the dock model refuses that import and falls back).

Panel IDS are not checked here: the editor's spawner registry is the only authority for
which tab ids exist, and a copy of that list in Python would be a second source of truth
that rots on the next rename. Unknown ids are dropped by the loader's sanitize step, and
EditorLayoutLibraryTest asserts every shipped id against the registry.

Usage: uv run --python 3.12 python -m ya_tools.checks.check_layout_documents
Exits 1 with a per-file reason on failure.
"""

from __future__ import annotations

import json
import sys
from pathlib import Path

from ya_tools.paths import REPO_ROOT  # the one path authority

ROOT = REPO_ROOT / "Engine/Config/Layout/Editor"

#: v2 is a dock document (tree + dockSpace); v5 is the window envelope whose records
#: embed those dock documents. Both are read by name from the C++ side, so a file
#: written with any other version parses and then places nothing.
DOCK_VERSION = 2
ENVELOPE_VERSION = 5
KNOWN_VERSIONS = {DOCK_VERSION: "dock document", ENVELOPE_VERSION: "window envelope"}

#: Fields that describe the machine rather than the arrangement. The shipped default is
#: read on a clean checkout of any machine, so it may not pin a size, a monitor or a
#: project path: a window record without them keeps the platform's own placement.
MACHINE_FIELDS = frozenset({"bounds", "hasOrigin", "monitor", "monitorName", "maximized",
                            "documentKey"})


def machine_fields(value, path=""):
    found = []
    if isinstance(value, dict):
        for key, item in value.items():
            here = f"{path}.{key}" if path else str(key)
            if key in MACHINE_FIELDS:
                found.append((here, item))
            found.extend(machine_fields(item, here))
    elif isinstance(value, list):
        for index, item in enumerate(value):
            found.extend(machine_fields(item, f"{path}[{index}]"))
    return found


def absolute_paths(value, path=""):
    found = []
    if isinstance(value, dict):
        for key, item in value.items():
            found.extend(absolute_paths(item, f"{path}.{key}" if path else str(key)))
    elif isinstance(value, list):
        for index, item in enumerate(value):
            found.extend(absolute_paths(item, f"{path}[{index}]"))
    elif isinstance(value, str) and value.startswith("/"):
        found.append((path, value))
    return found


def tree_leaf_ids(node, path="tree"):
    """Leaf ids in document order. A split is exactly two children, as the model reads it."""
    if not isinstance(node, dict):
        return [], [f"{path} is not an object"]
    kind = node.get("kind")
    if kind in ("leaf", "stack"):
        leaf = node.get("id")
        if not isinstance(leaf, str) or not leaf:
            return [], [f"{path} is a leaf with no id"]
        return [leaf], []
    if kind != "split":
        return [], [f"{path} has unknown kind {kind!r}"]
    children = node.get("children")
    if not isinstance(children, list) or len(children) != 2:
        return [], [f"{path} is a split without exactly two children"]
    leaves, problems = [], []
    for index, child in enumerate(children):
        found, childProblems = tree_leaf_ids(child, f"{path}.children[{index}]")
        leaves.extend(found)
        problems.extend(childProblems)
    return leaves, problems


def dock_document(document, path):
    """Check one v2 dock document. Returns (panels, problems)."""
    problems = []
    if not isinstance(document.get("tree"), dict):
        return [], [f"{path} has no tree"]
    leaves, treeProblems = tree_leaf_ids(document["tree"], f"{path}.tree")
    problems.extend(treeProblems)

    dock_space = document.get("dockSpace")
    if not isinstance(dock_space, dict) or not dock_space:
        problems.append(f"{path} has no dockSpace")
        dock_space = {}

    duplicated = sorted({leaf for leaf in leaves if leaves.count(leaf) > 1})
    problems.extend(f"{path} tree repeats leaf {leaf!r}" for leaf in duplicated)
    for leaf in leaves:
        if leaf not in dock_space:
            problems.append(f"{path} tree leaf {leaf!r} has no dockSpace record")
    for key in dock_space:
        if key not in leaves:
            problems.append(f"{path} dockSpace record {key!r} has no tree leaf")

    panels = []
    for key, record in dock_space.items():
        if not isinstance(record, dict):
            problems.append(f"{path} dockSpace {key!r} is not an object")
            continue
        names = record.get("panels")
        if not isinstance(names, list):
            problems.append(f"{path} dockSpace {key!r} has no panels array")
            continue
        for name in names:
            if not isinstance(name, str) or not name:
                problems.append(f"{path} dockSpace {key!r} has a non-string panel")
                continue
            panels.append(name)
        selected = record.get("selected")
        if selected is not None and selected not in names:
            problems.append(f"{path} dockSpace {key!r} selects {selected!r}, which it does not list")
        if not names and not record.get("persistentEmpty"):
            problems.append(f"{path} dockSpace {key!r} holds no panel")

    floating = document.get("floating", [])
    if not isinstance(floating, list):
        problems.append(f"{path} floating is not an array")
        floating = []
    for index, entry in enumerate(floating):
        names = entry.get("panels") if isinstance(entry, dict) else None
        if not isinstance(names, list) or not names:
            problems.append(f"{path} floating[{index}] holds no panel")
            continue
        panels.extend(name for name in names if isinstance(name, str))

    windows = document.get("windows", [])
    if not isinstance(windows, list):
        problems.append(f"{path} windows is not an array")
    return panels, problems


def envelope(document, path):
    """Check one v5 window envelope. Returns (panels, problems)."""
    problems = []
    windows = document.get("windows")
    if not isinstance(windows, list) or not windows:
        return [], [f"{path} has no windows array"]
    panels = []
    for index, record in enumerate(windows):
        here = f"{path}.windows[{index}]"
        if not isinstance(record, dict):
            problems.append(f"{here} is not an object")
            continue
        if record.get("role") not in ("main", "tornOff"):
            problems.append(f"{here} has unknown role {record.get('role')!r}")
        placed = 0
        for field in ("windowRoot", "ownedNested"):
            dock = record.get(field)
            if dock is None:
                continue
            if not isinstance(dock, dict):
                problems.append(f"{here}.{field} is not an object")
                continue
            if not dock:
                continue
            found, dockProblems = dock_document(dock, f"{here}.{field}")
            panels.extend(found)
            placed += len(found)
            problems.extend(dockProblems)
        if placed == 0:
            problems.append(f"{here} places no panel")
    return panels, problems


def check_document(path, payload):
    """Every rule for one shipped document. Returns the problems, empty when it is fine."""
    problems = []
    if not isinstance(payload, dict):
        return [f"{path} is not a JSON object"]

    problems.extend(f"{path} {where} is machine state ({value!r})"
                    for where, value in machine_fields(payload))
    problems.extend(f"{path} {where} holds an absolute path ({value!r})"
                    for where, value in absolute_paths(payload))

    version = payload.get("version")
    if version not in KNOWN_VERSIONS:
        return problems + [f"{path} has version {version!r}, which no reader accepts "
                           f"(known: {sorted(KNOWN_VERSIONS)})"]

    panels, structural = (dock_document(payload, path) if version == DOCK_VERSION
                          else envelope(payload, path))
    problems.extend(structural)

    if not panels:
        problems.append(f"{path} places no panel")
    duplicated = sorted({name for name in panels if panels.count(name) > 1})
    problems.extend(f"{path} places panel {name!r} more than once" for name in duplicated)
    return problems


def check(root=ROOT):
    """Judge every document under `root`. A root that is missing is itself a failure."""
    if not root.is_dir():
        return [f"{root} is missing"]
    documents = sorted(root.glob("*.json"))
    if not documents:
        return [f"{root}: no shipped layout documents"]

    problems = []
    for document in documents:
        try:
            payload = json.loads(document.read_text(encoding="utf-8"))
        except json.JSONDecodeError as error:
            problems.append(f"{document}: not JSON ({error})")
            continue
        problems.extend(check_document(document.name, payload))
    return problems


def selftest() -> int:
    """Both directions, because a checker that cannot go red proves nothing.

    The known-good document is the shape the editor actually ships; every known-bad one
    breaks a single rule, so a failure names the rule that stopped working.
    """
    good_dock = {
        "version": DOCK_VERSION,
        "tree": {"kind": "leaf", "id": "page"},
        "dockSpace": {"page": {"role": "page", "panels": ["level-editor"], "selected": "level-editor"}},
        "floating": [],
    }
    good_envelope = {
        "version": ENVELOPE_VERSION,
        "windows": [
            {"role": "main", "windowId": 1, "windowRoot": good_dock,
             "ownedNested": {"version": DOCK_VERSION,
                             "tree": {"kind": "leaf", "id": "tools"},
                             "dockSpace": {"tools": {"panels": ["viewport"]}},
                             "floating": []}},
        ],
    }

    def with_field(document, key, value):
        changed = json.loads(json.dumps(document))
        changed["windows"][0][key] = value
        return changed

    def with_dock(document, dock):
        changed = json.loads(json.dumps(document))
        changed["windows"][0]["windowRoot"] = dock
        return changed

    known_bad = (
        ("window geometry", with_field(good_envelope, "bounds", [0, 33, 1450, 816])),
        ("window origin", with_field(good_envelope, "hasOrigin", True)),
        ("monitor index", with_field(good_envelope, "monitor", 0)),
        ("monitor name", with_field(good_envelope, "monitorName", "Built-in Retina Display")),
        ("project path", with_field(good_envelope, "documentKey", "/abs/Scene.scene.json")),
        ("unknown version", {**json.loads(json.dumps(good_envelope)), "version": 4}),
        ("no panels", with_dock(good_envelope, {"version": DOCK_VERSION,
                                                "tree": {"kind": "leaf", "id": "page"},
                                                "dockSpace": {"page": {"panels": []}}})),
        ("leaf without a dock record", with_dock(good_envelope, {"version": DOCK_VERSION,
                                                                "tree": {"kind": "leaf", "id": "page"},
                                                                "dockSpace": {"other": {"panels": ["viewport"]}}})),
        ("dock record without a leaf", with_dock(good_envelope, {"version": DOCK_VERSION,
                                                               "tree": {"kind": "leaf", "id": "page"},
                                                               "dockSpace": {"page": {"panels": ["viewport"]},
                                                                             "stray": {"panels": ["hierarchy"]}}})),
        ("panel in two docks", with_dock(good_envelope, {"version": DOCK_VERSION,
                                                         "tree": {"kind": "split", "orientation": "vertical",
                                                                  "ratio": 0.5, "children": [
                                                                      {"kind": "leaf", "id": "a"},
                                                                      {"kind": "leaf", "id": "b"}]},
                                                         "dockSpace": {"a": {"panels": ["viewport"]},
                                                                       "b": {"panels": ["viewport"]}}})),
    )

    # Expected is "silent" or "reported": a break may trip more than one rule (a project path
    # is both machine state and an absolute path), and pinning the exact count would make the
    # selftest fail for a reason that is not a regression.
    cases = [("the shipped shape", good_envelope, False), ("a v2 dock document", good_dock, False)]
    cases += [(f"a document with {label}", document, True) for label, document in known_bad]
    for label, document, expect_reported in cases:
        problems = check_document("selftest.json", document)
        if bool(problems) != expect_reported:
            verdict = "reported" if problems else "passed silently"
            print(f"selftest FAILED: {label} {verdict}, expected the opposite")
            for problem in problems:
                print(f"  {problem}")
            return 1
    print(f"selftest OK: {len(cases)} cases; the shipped shape and a bare dock document pass, "
          f"{len(known_bad)} single-rule breaks are reported")
    return 0


def main() -> int:
    import argparse

    parser = argparse.ArgumentParser(description="Keep the shipped editor layouts machine independent.")
    parser.add_argument("--root", type=Path, default=ROOT)
    parser.add_argument("--selftest", action="store_true")
    args = parser.parse_args()
    if args.selftest:
        return selftest()

    problems = check(args.root)
    if problems:
        for problem in problems:
            print(f"LAYOUT {problem}", file=sys.stderr)
        return 1
    count = len(sorted(args.root.glob("*.json")))
    print(f"shipped layouts: ok ({count} documents, no machine state, panels present, "
          f"tree and dockSpace agree)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
