#!/usr/bin/env python3
"""Tracked-path lint: reject paths a Windows checkout cannot materialize.

`:` is the VFS mount separator in this engine, not a physical path character.
When code resolves a `Content:...` path while no `Content` mount is installed,
translatePath() falls back to treating the whole string as a physical relative
path and writes a literal `Content:...` directory. Git will happily track that
file, and `git checkout` then fails on Windows, which rejects `:` in a path
component. Tests that need such a path must mount the prefix into a scratch
root instead of letting it land in the tree.

Exit code 0 when clean, 1 when a tracked path contains `:`.

Usage:
    uv run --python 3.12 python -m ya_tools.checks.path_lint [--root <workspace>]
"""

from __future__ import annotations

import argparse
import subprocess
import sys
from pathlib import Path
from ya_tools.paths import REPO_ROOT  # the one path authority
from ya_tools import launch  # the one place this tooling records a child process


def tracked_paths(root: Path) -> list[str]:
    result = launch.probe(
        ["git", "-C", str(root), "ls-files", "-z"],
        check=True,
        capture_output=True,
    )
    return [p for p in result.stdout.split("\0") if p]


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=REPO_ROOT, help="workspace root (default: this checkout)")
    args = parser.parse_args()

    offenders = [path for path in tracked_paths(args.root) if ":" in path]
    for path in offenders:
        print(f"tracked path contains ':': {path}", file=sys.stderr)
    if offenders:
        print(
            f"path_lint: {len(offenders)} tracked path(s) cannot be checked out on Windows",
            file=sys.stderr,
        )
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
