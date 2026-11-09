#!/usr/bin/env python3
"""Reject shell scripts outside the two documented bootstrap locations.

The engine builds and runs on three platforms, and only one of them has a POSIX
shell. A `.sh` under `Script/`, `Example/` or `Engine/` is therefore an
"it works on my machine" entry point: the Windows checkout cannot run it, and the
same logic written in Python runs everywhere `uv` does (which is where every
other agent script already lives).

Two locations stay legal, and both are bootstrap-only:

  * the repository root -- a `.sh` / `.bat` there may exist, but it may only
    forward to a Python entry point (a launcher a person double-clicks);
  * third-party and plugin subtrees -- not ours to police.

Everything else must be Python. Exit 0 when clean, 1 when a tracked shell script
sits where only Python may live.

Usage:
    uv run --python 3.12 python -m ya_tools.checks.check_no_shell_scripts [--root <workspace>]
"""

from __future__ import annotations

import argparse
import subprocess
import sys
from pathlib import Path
from ya_tools.paths import REPO_ROOT  # the one path authority
from ya_tools import launch  # the one place this tooling records a child process

#: Roots whose shell scripts are somebody else's code.
VENDORED = ("Engine/ThirdParty/", "Engine/Plugins/")

#: A root-level launcher may exist, but it must only forward to Python. Anything
#: that reads like logic in one is the same problem moved one directory up.
LAUNCHER_MAX_LINES = 12

SHELL_SUFFIXES = (".sh", ".bash", ".zsh", ".command")


def tracked_paths(root: Path) -> list[str]:
    result = launch.probe(
        ["git", "-C", str(root), "ls-files", "-z"],
        check=True,
        capture_output=True,
    )
    return [p for p in result.stdout.split("\0") if p]


def is_shell(path: str) -> bool:
    return path.lower().endswith(SHELL_SUFFIXES)


def is_launcher(path: str, root: Path) -> bool:
    """A root-level shell file that only forwards to Python."""
    text = (root / path).read_text(encoding="utf-8", errors="replace")
    lines = [line for line in text.splitlines() if line.strip() and not line.lstrip().startswith("#")]
    if len(lines) > LAUNCHER_MAX_LINES:
        return False
    return any("python" in line for line in lines)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=REPO_ROOT, help="workspace root (default: this checkout)")
    args = parser.parse_args()

    offenders: list[str] = []
    for path in tracked_paths(args.root):
        if not is_shell(path):
            continue
        if path.startswith(VENDORED):
            continue
        if "/" not in path and is_launcher(path, args.root):
            continue
        offenders.append(path)

    if not offenders:
        print("[no-shell] no tracked shell scripts outside the bootstrap launchers")
        return 0

    print("[no-shell] shell scripts must be Python outside the repository root:", file=sys.stderr)
    for path in offenders:
        print(f"  {path}", file=sys.stderr)
    print(
        "\n  A shell script is a POSIX-only entry point: it does not run on the\n"
        "  Windows checkout, and the logic it holds has no reason to be POSIX-only.\n"
        "  Port it to Script/*.py (uv) instead. A root-level .sh/.bat may stay only\n"
        "  as a launcher that forwards to Python.",
        file=sys.stderr,
    )
    return 1


if __name__ == "__main__":
    raise SystemExit(main())
