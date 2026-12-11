#!/usr/bin/env python3
"""Fail when a tracked agent document names a branch that will never be pushed.

The engine repository is published, but the recovery line works against a branch that stays
local. A document that cites it is either a dangling reference after the push or has to be
deleted before it -- and deleting whole files is how the previous round of records was lost.

So the mention is frozen: files that already have some may keep them (they may shrink, never
grow), and any other file that starts mentioning it fails here. New records belong to the
out-of-tree records repository, which is not pushed and may cite anything.

Run from anywhere. `--self-test` checks the matcher itself.
"""

from __future__ import annotations

import re
import subprocess
import sys
from pathlib import Path

from ya_tools.paths import REPO_ROOT

REPO: Path = REPO_ROOT

#: The branch that is never pushed. Matched case-insensitively, as a whole word.
UNPUSHED = re.compile(r"\boldmain\b", re.IGNORECASE)

#: Frozen budget per tracked document, measured when this gate was introduced. It may only
#: shrink; a file that disappears from the tree simply stops being read.
BUDGET: dict[str, int] = {
    ".agents/architect/domains/render.md": 1,
    ".agents/plan/shadow-jitter-closed-loop.md": 7,
    ".agents/plan/shadow-three-symptoms.md": 1,
    ".agents/plan/ui-authoring-workflow/render-switch-audit.md": 3,
    ".agents/plan/ui-authoring-workflow/shadow-oldmain-diff.md": 12,
    ".agents/review/editor-component-undo-fuzz-2026-11-18.md": 8,
    ".agents/review/editor-ui-find-fuzz-2026-11-18.md": 6,
}


def matching_lines(text: str) -> list[int]:
    """1-based line numbers that mention the unpushed branch."""
    return [number for number, line in enumerate(text.splitlines(), start=1) if UNPUSHED.search(line)]


def tracked_documents() -> list[str]:
    # launch-ok: a VCS read of the index, not a build or run step; printing the argv on every
    # lint pass would bury the report it is part of.
    result = subprocess.run(
        ["git", "-C", str(REPO), "ls-files", "-z", ".agents"],
        capture_output=True,
        check=True,
    )
    return [entry for entry in result.stdout.decode().split("\0") if entry.endswith(".md")]


def violations() -> list[str]:
    problems: list[str] = []
    total = 0
    for relative in tracked_documents():
        path = REPO / relative
        if not path.is_file():
            continue
        lines = matching_lines(path.read_text(encoding="utf-8", errors="replace"))
        if not lines:
            continue
        total += len(lines)
        budget = BUDGET.get(relative, 0)
        if len(lines) > budget:
            where = ", ".join(str(number) for number in lines[:6])
            problems.append(f"{relative}: {len(lines)} mention(s), budget {budget} (lines {where})")
    if not problems:
        print(f"record provenance: {total} frozen mention(s) in {len(BUDGET)} file(s), nothing new")
    return problems


def self_test() -> int:
    checks = [
        ("a mention is caught", matching_lines("按 oldmain 的实现搬运") == [1]),
        ("a mention mid-line is caught", matching_lines("x\n参考 oldmain 的注释\ny") == [2]),
        ("the word inside another word is not caught", matching_lines("oldmainish") == []),
        ("an ordinary sentence passes", matching_lines("现在看起来像设计如此") == []),
    ]
    failed = [name for name, ok in checks if not ok]
    for name, ok in checks:
        print(f"  {'ok  ' if ok else 'FAIL'} {name}")
    if failed:
        print(f"record-provenance self-test: {len(failed)} case(s) failed")
        return 1
    print("record-provenance self-test: 5 checks, all passed" if len(checks) == 5 else "record-provenance self-test: passed")
    return 0


def main(argv: list[str]) -> int:
    if len(argv) > 1 and argv[1] == "self-test":
        return self_test()
    problems = violations()
    for line in problems:
        print(f"[record-provenance] {line}")
    if problems:
        print("Move the record to the out-of-tree records repository; do not grow this budget.")
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
