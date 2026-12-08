#!/usr/bin/env python3
"""The check table must classify every row, and its exceptions must not rot.

`ya_tools.checks` decides where a row runs from what the row IS: a script that is the
tooling's own test is a suite, a row that needs a configured build or a display is an audit
of this machine, a row that judges a generated artifact is freshness, and the rest is tree
consistency. Only the first two stages run in a working session (`./ya lint`), because the
audits need a build and the suites are tests.

Derivation is the point: a hand-kept list of "slow ones" is what put 19 test suites inside
the lint budget in the first place. But two escapes remain -- a script whose name does not
say it is a test (`image_diff.py`), and a row that judges machine state without a build
need (`worktree-state`) -- so this gate keeps them honest:

  * every row's kind is one of the four;
  * every SUITE_OVERRIDES name is still needed (the script does NOT match the naming rule);
  * every AUDIT_OVERRIDES name is still needed (the row has no build/display need);
  * the static stage is non-empty and every row it would run has a script on disk.

Usage: uv run --python 3.12 python -m ya_tools.checks.check_lint_registry
"""

from __future__ import annotations

import datetime
import sys

from ya_tools.checks import (AUDIT_OVERRIDES, CHECKS, KNOWN_RED, SCRIPT_DIR, STATIC_KINDS,
                             SUITE_OVERRIDES, SUITE_PATTERN)

KINDS = {"tree", "freshness", "audit", "suite"}


def main() -> int:
    problems: list[str] = []
    names = [row.name for row in CHECKS]
    duplicates = sorted({name for name in names if names.count(name) > 1})
    problems += [f"duplicate row name: {name}" for name in duplicates]

    for row in CHECKS:
        if row.kind not in KINDS:
            problems.append(f"{row.name}: unknown kind {row.kind!r}")
            continue
        script = SCRIPT_DIR / row.script
        if not script.is_file():
            problems.append(f"{row.name}: {row.script} does not exist")
        if row.kind == "suite" and row.name in SUITE_OVERRIDES and SUITE_PATTERN.search(row.script):
            problems.append(f"{row.name}: in SUITE_OVERRIDES but its script now matches the naming"
                            " rule -- delete the override")
        if row.kind == "audit" and row.name in AUDIT_OVERRIDES and \
                any(need != "python-env" for need in row.needs):
            problems.append(f"{row.name}: in AUDIT_OVERRIDES but it now declares a build need"
                            " -- delete the override")

    # A KNOWN_RED entry is a promise with a deadline. An unparseable date, a name that is not a
    # row, or an entry already past its date would silently weaken the commit gate, so they fail
    # here -- in the table's own lint run -- instead of at commit time by whoever is unlucky.
    for name, entry in KNOWN_RED.items():
        if name not in names:
            problems.append(f"KNOWN_RED names {name!r}, which is not a row")
            continue
        if len(entry) != 3:
            problems.append(f"KNOWN_RED[{name}] must be (owner, reason, YYYY-MM-DD)")
            continue
        owner, reason, expires = entry
        if not owner or not reason:
            problems.append(f"KNOWN_RED[{name}] needs a non-empty owner and reason")
        try:
            deadline = datetime.date.fromisoformat(expires)
        except ValueError:
            problems.append(f"KNOWN_RED[{name}] expiry {expires!r} is not YYYY-MM-DD")
            continue
        if deadline < datetime.date.today():
            problems.append(f"KNOWN_RED[{name}] expired on {expires}: fix it or delete the entry")

    static = [row for row in CHECKS if row.kind in STATIC_KINDS]
    if not static:
        problems.append("the static stage is empty: ./ya lint would check nothing")

    # The commit hook and the edit-time stage must consume one rule table. Without this row,
    # `./ya lint` can be green while the same tree is refused at commit time.
    worktree_gate = [row for row in CHECKS
                     if row.script == "ya_tools/checks/ya_agent_commit_gate.py"
                     and "--worktree" in row.arguments]
    if not worktree_gate:
        problems.append("no commit-gate row runs the hook's RULES on the working tree")

    if problems:
        for problem in problems:
            print(f"lint-registry: {problem}")
        return 1
    counts = {kind: sum(1 for row in CHECKS if row.kind == kind) for kind in sorted(KINDS)}
    print("lint-registry: " + ", ".join(f"{kind} {count}" for kind, count in counts.items())
          + f" (static stage: {len(static)} rows)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
