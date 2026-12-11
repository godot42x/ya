#!/usr/bin/env python3
"""Every lint-candidate shape is either enforced or adjudicated; none sits as "proposed" forever.

`ya_lint_candidates` indexes shapes that already shipped once. Deciding whether a shape becomes a
RULES entry is a review judgement (code-review skill, 从纠正到规则), and until now that judgement
lived only in the session that made it: three shapes -- const-cast, catch-all, reinterpret-cast --
sat unenforced with no record of anyone having looked at them. The mechanism ran; its output was
not kept.

The record is a fixed artifact: `.agents/review/lint-candidates-<date>.md`, one table row per shape
whose second column is the decision:

    | reinterpret-cast | 拒绝 | 2026-12-08 | 结算到 backend 的 ABI 断言，全局 warn 会被豁免淹没 |

This gate judges the two mechanical halves of that record:

  * every SIGNAL is enforced (its `covered_by` names a RULES entry) or decided (a row in some
    lint-candidates document names it with one of DECISIONS);
  * a shape decided 采纳 is actually in RULES -- an adopted decision with no rule is the same rot
    under a better word, and a decided row whose shape no longer exists is a record pointing at
    nothing.

What it cannot judge is whether the reason is any good. That stays where the judgement was made.

Usage:
    uv run --python 3.12 python -m ya_tools.checks.check_lint_candidates_settled [--self-test]
"""

from __future__ import annotations

import argparse
import re
import sys

from ya_tools.paths import REPO_ROOT

REVIEW_DIR = REPO_ROOT / ".agents" / "review"
DOC_PATTERN = "lint-candidates-*.md"
DECISIONS = ("采纳", "拒绝", "退役")
#: `| <shape id> | <decision> | ... |`. The header row cannot match: its first cell is not an id.
DECISION_ROW = re.compile(r"^\|[ \t]*([a-z0-9][a-z0-9-]*)[ \t]*\|[ \t]*(采纳|拒绝|退役)[ \t]*\|",
                          re.MULTILINE)


def parse_decisions(docs: dict[str, str]) -> dict[str, tuple[str, str]]:
    """shape id -> (decision, document that records it). The first record of an id wins."""
    decided: dict[str, tuple[str, str]] = {}
    for label, text in docs.items():
        for match in DECISION_ROW.finditer(text):
            decided.setdefault(match.group(1), (match.group(2), label))
    return decided


def judge(signals: list[tuple[str, str]], rule_ids: set[str],
          docs: dict[str, str]) -> list[str]:
    """Problems for a candidate catalog given the rules it may be covered by."""
    decided = parse_decisions(docs)
    problems: list[str] = []
    for shape, covered_by in signals:
        if covered_by and covered_by in rule_ids:
            continue
        recorded = decided.get(shape)
        if recorded is None:
            problems.append(
                shape + ": no RULES entry and no decision; record one in .agents/review/" + DOC_PATTERN
                + " as '| " + shape + " | " + "/".join(DECISIONS) + " | <date> | <reason> |'")
        elif recorded[0] == "采纳":
            problems.append(
                shape + ": " + recorded[1] + " decides 采纳, but no RULES entry covers it"
                " -- add the rule, or record 拒绝 instead")
    known = {shape for shape, _ in signals}
    for shape, (decision, label) in sorted(decided.items()):
        if shape not in known:
            problems.append(
                label + ": records " + shape + " as " + decision
                + ", but no SIGNAL has that id -- delete the row")
    return problems


DOC = """
| shape | decision | date | reason |
| --- | --- | --- | --- |
| const-cast | 拒绝 | 2026-12-08 | no incident |
"""
ADOPTED = """
| shape | decision | date | reason |
| --- | --- | --- | --- |
| const-cast | 采纳 | 2026-12-08 | shipped twice |
"""
STALE = """
| shape | decision | date | reason |
| --- | --- | --- | --- |
| gone-shape | 退役 | 2026-12-08 | retired earlier |
"""

CASES: tuple[tuple[str, list[tuple[str, str]], set[str], dict[str, str], bool], ...] = (
    ("a shape covered by a rule passes", [("a", "rule-a")], {"rule-a"}, {}, True),
    ("an undecided shape fails", [("a", "")], set(), {}, False),
    ("a recorded 拒绝 passes", [("const-cast", "")], set(), {"d.md": DOC}, True),
    ("a recorded 采纳 with no rule fails", [("const-cast", "")], set(), {"d.md": ADOPTED}, False),
    ("a record for a shape that no longer exists fails", [("a", "rule-a")], {"rule-a"},
     {"d.md": STALE}, False),
    ("a covered_by naming an absent rule falls back to the decision path", [("a", "rule-gone")],
     {"rule-a"}, {}, False),
)


def run_self_test() -> int:
    failures = 0
    for name, signals, rules, docs, should_pass in CASES:
        problems = judge(signals, rules, docs)
        ok = (not problems) == should_pass
        print("self-test " + ("PASS" if ok else "FAIL") + ": " + name)
        if not ok:
            failures += 1
            for problem in problems:
                print("    " + problem)
    total = len(CASES)
    print("self-test: " + str(total - failures) + "/" + str(total) + " as expected")
    return 1 if failures else 0


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(
        description="Lint candidates are enforced or adjudicated (see the module docstring).")
    parser.add_argument("--self-test", action="store_true",
                        help="mutation cases: each must turn this gate red or green")
    args = parser.parse_args(argv)
    if args.self_test:
        return run_self_test()

    from ya_tools.checks.ya_agent_commit_gate import RULES
    from ya_tools.checks.ya_lint_candidates import SIGNALS

    docs = {path.name: path.read_text(encoding="utf-8", errors="replace")
            for path in sorted(REVIEW_DIR.glob(DOC_PATTERN))}
    problems = judge([(signal.id, signal.covered_by) for signal in SIGNALS], set(RULES), docs)
    for problem in problems:
        print("LINT CANDIDATE " + problem)
    if problems:
        print("")
        print(str(len(problems)) + " problem(s): every candidate shape is either covered by RULES"
              " or decided in " + DOC_PATTERN)
        return 1
    print("lint candidates: ok (" + str(len(SIGNALS)) + " shape(s), " + str(len(docs))
          + " decision document(s))")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))