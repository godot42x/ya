#!/usr/bin/env python3
"""Reject Game UI in scenes that automation captures.

Why this exists: code-mounted UI once put a panel and two text runs into every
HelloMaterial capture, and font rasterisation made those screenshots incomparable
between machines. The demo UI now lives in a scene document, which fixes the source
but not the habit -- the next person can still add a widget entry to a capture scene
and only notice when a md5 moves.

The rule is reference-based, not "no scene may carry UI": GameUiDemo legitimately
does. Capture scripts live in engine integration and each project’s test automation.
Those must have no widget entries at all.

Build-free and read-only: run from anywhere, or through ./ya ci --group gates.
"""

from __future__ import annotations

import json
import re
import sys
from pathlib import Path

from ya_tools.paths import REPO_ROOT  # the one path authority

REPO = REPO_ROOT

#: Where capture scripts live: the automation tree, and (since the project migration) the
#: Example project's own test automation. Scanning both keeps a moved capture script inside the
#: rule instead of silently leaving its scope.
SCRIPT_ROOTS = ("Example/*/Tests/Automation", "Engine/Test/Integration")

SCENE = re.compile(r"([\w./-]+\.scene\.json)")


def script_references() -> dict[str, set[str]]:
    """scene path -> the scripts that name it."""
    references: dict[str, set[str]] = {}
    scripts = [path for pattern in SCRIPT_ROOTS for root in REPO.glob(pattern)
               for path in sorted(root.glob("**/*.py"))]
    for path in scripts:
        if path.resolve() == Path(__file__).resolve():
            continue
        text = path.read_text(errors="ignore")
        for match in SCENE.finditer(text):
            relative = match.group(1)
            # Scripts quote scenes either repo-relative or project-relative.
            candidates = [REPO / relative]
            candidates += [REPO / "Example" / relative, REPO / "Engine" / relative]
            for candidate in candidates:
                if candidate.is_file():
                    references.setdefault(candidate.resolve().relative_to(REPO).as_posix(), set()).add(
                        path.relative_to(REPO).as_posix())
                    break
    return references


def widget_entries(scene: Path) -> int:
    try:
        document = json.loads(scene.read_text(encoding="utf-8"))
    except (json.JSONDecodeError, OSError) as error:
        print(f"CAPTURE-UI {scene.relative_to(REPO)}: unreadable scene ({error})")
        return -1
    entries = document.get("widgetEntries")
    return len(entries) if isinstance(entries, list) else 0


def main() -> int:
    references = script_references()
    failures = 0
    for scene_path, scripts in sorted(references.items()):
        scene = REPO / scene_path
        if not scene.is_file():
            continue
        count = widget_entries(scene)
        if count < 0:
            failures += 1
            continue
        if count:
            failures += 1
            print(f"CAPTURE-UI {scene_path} carries {count} widget entr"
                  f"{'y' if count == 1 else 'ies'} but is captured by {', '.join(sorted(scripts))}")
    if failures:
        print(f"\n{failures} capture scene(s) carry Game UI; a captured frame must show the world alone")
        return 1
    print(f"capture scenes: ok ({len(references)} referenced, no widget entries)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
