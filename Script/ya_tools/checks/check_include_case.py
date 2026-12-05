#!/usr/bin/env python3
"""Verify that every includes("...") in the build scripts matches the tracked path *exactly*.

Git stores paths byte for byte, and a checkout reproduces that case. macOS and Windows do not care, so a
mismatch between an include string and the tracked name builds happily on a developer machine and fails on
a case-sensitive filesystem (Linux CI) with "file not found" pointing at a path that looks correct.

Run from anywhere: uv run python -m ya_tools.checks.check_include_case
Exit code 0 when every include resolves, 1 otherwise (each mismatch is printed).
"""

from __future__ import annotations

import re
import subprocess
import sys
from pathlib import Path

from ya_tools.paths import REPO_ROOT  # the one path authority
from ya_tools import launch  # the one place this tooling records a child process

REPO = REPO_ROOT
INCLUDE = re.compile(r'includes\(\s*"([^"]+)"')


def tracked_paths() -> set[str]:
    out = launch.run(["git", "ls-files"], cwd=REPO, capture_output=True, text=True, check=True).stdout
    return set(out.splitlines())


def lua_scripts() -> list[Path]:
    out = launch.run(["git", "ls-files", "*.lua"], cwd=REPO, capture_output=True, text=True,
                         check=True).stdout
    # A path in the index is not a path on disk: an uncommitted deletion still
    # lists here, and reading it would fail the check with a traceback instead of
    # reporting what it found.
    return [REPO / p for p in out.splitlines() if (REPO / p).is_file()]


def main() -> int:
    tracked = tracked_paths()
    missing: list[tuple[str, str, str]] = []
    for script in lua_scripts():
        for target in INCLUDE.findall(script.read_text(encoding="utf-8")):
            resolved = (script.parent / target).resolve()
            try:
                relative = resolved.relative_to(REPO).as_posix()
            except ValueError:
                continue  # outside the repository: not ours to check
            if resolved.is_dir():
                continue  # includes("./dir") is legal; the directory records no case to compare
            if relative not in tracked:
                # a close match (only case differs) is the interesting failure
                lower = {p.lower(): p for p in tracked}
                suggestion = lower.get(relative.lower(), "")
                missing.append((script.relative_to(REPO).as_posix(), target, suggestion))

    for script, target, suggestion in missing:
        print(f"MISMATCH {script}: includes(\"{target}\")")
        if suggestion:
            print(f"         tracked as: {suggestion}")
        else:
            print("         not tracked at all")
    if missing:
        print(f"\n{len(missing)} include(s) do not match the tracked path (a case-sensitive checkout "
              f"would fail)")
        return 1
    print(f"include case: ok ({len(lua_scripts())} scripts)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
