#!/usr/bin/env python3
"""Parse every tracked Python file with the interpreter this checkout DECLARES.

The repository's Python is not one program: it is ~150 tracked files under Script/, Example/ and
Engine/Test/, run one at a time, so a
syntax error used to surface only when that file's turn came -- sometimes months later, and
always in the middle of someone else's task. This check is the cheap whole-tree answer.

It is not a style check. It answers one question -- does this file parse -- and it answers it
under the declared interpreter (.python-version), because parsing under the machine's system
python would test a different language. That is the same reason the launcher, the commit hook
and the shader generators all go through uv.

    Script/ya_tools/checks/ya_python_syntax_lint.py [paths...]

Exit codes: 0 every file parses; 1 syntax errors; 2 wrong interpreter (environment).
"""

from __future__ import annotations

import ast
import subprocess
import sys
import warnings
from pathlib import Path

from ya_tools.paths import REPO_ROOT  # the one path authority
from ya_tools import launch  # the one place this tooling records a child process

REPO = REPO_ROOT
PYTHON_VERSION_FILE = REPO / ".python-version"


def declared_version() -> str:
    try:
        return PYTHON_VERSION_FILE.read_text(encoding="utf-8").strip().splitlines()[0].strip()
    except (OSError, IndexError):
        return ""


def tracked_python() -> list[str]:
    """Every Python file git tracks. Untracked scratch files are not the repository's code."""
    result = launch.probe(
        ["git", "-C", str(REPO), "ls-files", "-z", "--", "*.py"],
        check=True,
        capture_output=True,
    )
    return [entry for entry in result.stdout.split("\0") if entry]


def main(argv: list[str]) -> int:
    wanted = declared_version()
    running = f"{sys.version_info.major}.{sys.version_info.minor}"
    if wanted and running != wanted:
        print(f"[python-syntax] this checkout declares Python {wanted} but this is {running}", file=sys.stderr)
        print(f"[python-syntax] run it with the declared interpreter: uv run --python {wanted} "
              "python -m ya_tools.checks.ya_python_syntax_lint", file=sys.stderr)
        return 2

    paths = argv or tracked_python()
    broken: list[str] = []
    for relative in paths:
        path = REPO / relative
        try:
            source = path.read_bytes()
        except OSError as error:
            broken.append(f"{relative}: unreadable ({error})")
            continue
        try:
            # A SyntaxWarning ("invalid escape sequence in a docstring" is the one this tree
            # has) is the compiler's style complaint about a file that parses fine. It is not
            # what this gate asks, and printing it would put a pre-existing note in every run.
            with warnings.catch_warnings():
                warnings.simplefilter("ignore", SyntaxWarning)
                ast.parse(source, filename=relative)
        except SyntaxError as error:
            where = f"{error.lineno}" if error.lineno else "?"
            broken.append(f"{relative}:{where}: {error.msg}")

    for line in broken:
        print(f"SYNTAX {line}")
    if broken:
        print(f"\n{len(broken)} file(s) do not parse under Python {running}")
        return 1
    print(f"[python-syntax] {len(paths)} file(s) parse under Python {running}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
