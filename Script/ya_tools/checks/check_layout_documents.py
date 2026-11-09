#!/usr/bin/env python3
"""Keep the shipped editor layouts machine independent and panel-bearing.

A shipped layout is content: nothing type-checks it, and a broken one degrades every
editor session to "no layout" without an error. Two failures have bitten before, so this
gate looks for exactly them:

1. machine state inside a shipped document -- an absolute path (a document key pinned to
   one specific project) or a monitor name; a fresh clone would inherit it;
2. a document that places no panel -- it parses, so the loader accepts it, and the editor
   opens with empty docks.

Exits 1 with a per-file reason on failure. The document directory is resolved from the
repository root (ya_tools.paths), not from the caller's working directory.
"""

from __future__ import annotations

import json
import sys
from pathlib import Path

from ya_tools.paths import REPO_ROOT  # the one path authority

ROOT = REPO_ROOT / "Engine/Config/Layout/Editor"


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


def monitor_names(value, path=""):
    found = []
    if isinstance(value, dict):
        for key, item in value.items():
            if key == "monitorName":
                found.append((f"{path}.{key}" if path else key, item))
            found.extend(monitor_names(item, f"{path}.{key}" if path else str(key)))
    elif isinstance(value, list):
        for index, item in enumerate(value):
            found.extend(monitor_names(item, f"{path}[{index}]"))
    return found


def panel_lists(value, path=""):
    found = []
    if isinstance(value, dict):
        for key, item in value.items():
            if key == "panels" and isinstance(item, list) and item:
                found.append(f"{path}.panels" if path else "panels")
            found.extend(panel_lists(item, f"{path}.{key}" if path else str(key)))
    elif isinstance(value, list):
        for index, item in enumerate(value):
            found.extend(panel_lists(item, f"{path}[{index}]"))
    return found


def main() -> int:
    if not ROOT.is_dir():
        print(f"layout gate: {ROOT} is missing", file=sys.stderr)
        return 1

    failures = []
    documents = sorted(ROOT.glob("*.json"))
    if not documents:
        failures.append(f"{ROOT}: no shipped layout documents")

    for document in documents:
        try:
            payload = json.loads(document.read_text())
        except json.JSONDecodeError as error:
            failures.append(f"{document}: not JSON ({error})")
            continue

        for path, value in absolute_paths(payload):
            failures.append(f"{document}: {path} holds an absolute path ({value!r})")
        for path, value in monitor_names(payload):
            failures.append(f"{document}: {path} names a monitor ({value!r})")
        if not panel_lists(payload):
            failures.append(f"{document}: places no panel")

    if failures:
        for failure in failures:
            print(f"LAYOUT {failure}", file=sys.stderr)
        return 1

    print(f"shipped layouts: ok ({len(documents)} documents, no machine state, panels present)")
    return 0


if __name__ == "__main__":
    sys.exit(main())