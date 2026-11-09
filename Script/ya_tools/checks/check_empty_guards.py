#!/usr/bin/env python3
"""Find preprocessor guards whose body is empty.

A guard with nothing inside is a leftover: something was deleted from it and the shell stayed, so the file
reads as if the condition still governs something. This tree acquired three of them when a commit removed
the Vulkan includes from render files and left the surrounding #ifdef behind.

A body counts as non-empty if it contains anything other than comments and blank lines -- including
preprocessor directives, which is where the first version of this check was wrong: an #if whose body is
only #define/#elif looked empty to it.

Run from anywhere. Exit code 1 when something is empty.
"""

from __future__ import annotations

import subprocess
import sys
from pathlib import Path

from ya_tools.paths import REPO_ROOT  # the one path authority

REPO = REPO_ROOT
ROOTS = ("Engine/Source", "Engine/Programs", "Engine/Test")


def sources() -> list[Path]:
    files: list[Path] = []
    for root in ROOTS:
        files += list((REPO / root).rglob("*.cpp"))
        files += list((REPO / root).rglob("*.h"))
    return files


def strip_comment(line: str) -> str:
    stripped = line.strip()
    for marker in ("//", "/*", "*"):
        if stripped.startswith(marker):
            return ""
    return stripped


def empty_guards(path: Path) -> list[int]:
    lines = path.read_text(errors="ignore").splitlines()
    found: list[int] = []
    index = 0
    while index < len(lines):
        head = lines[index].strip()
        if head.startswith(("#ifdef ", "#ifndef ", "#if ")):
            depth, cursor, body = 1, index + 1, []
            while cursor < len(lines) and depth:
                line = lines[cursor].strip()
                if line.startswith(("#ifdef ", "#ifndef ", "#if ")):
                    if depth == 1:
                        # a nested conditional is content in its own right: an outer guard whose body is
                        # only an inner #if/#elif/#endif selects macros, it does not sit empty
                        body.append(line)
                    depth += 1
                elif line.startswith("#endif"):
                    depth -= 1
                    if depth == 0:
                        break
                elif depth == 1 and strip_comment(line):
                    body.append(line)
                cursor += 1
            if depth == 0 and not body:
                found.append(index + 1)
            index = cursor
        index += 1
    return found


def main() -> int:
    total = 0
    for path in sources():
        for line in empty_guards(path):
            total += 1
            print(f"EMPTY GUARD {path.relative_to(REPO)}:{line}")
    if total:
        print(f"\n{total} guard(s) with an empty body")
        return 1
    print("preprocessor guards: ok (no empty bodies)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
