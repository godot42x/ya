#!/usr/bin/env python3
"""Known-shape index for lint proposals -- not a discovery engine.

The signal catalog below is hardcoded: it only covers shapes someone already named. The
open-ended step (deciding whether a new correction is mechanically checkable) is a review
judgment, defined in .agents/skills/code-review/SKILL.md ("从纠正到规则"). This tool scans a
range for the catalog plus correction-shaped subjects so the catalog does not have to be
remembered; it never edits RULES and never blocks a commit.

    python -m ya_tools.checks.ya_lint_candidates [RANGE] [--out PATH]

RANGE defaults to main..HEAD. A signal an existing rule already covers is marked as
enforced instead of proposed again.
"""

from __future__ import annotations

import argparse
import collections
import dataclasses
import re
import sys
from pathlib import Path

from ya_tools.checks.ya_agent_commit_gate import CORRECTION_SUBJECT, RULES, git

HEADING = re.compile(r"^\x01([0-9a-f]{7,40})\x00(.*)$")
CODE_SCOPE = re.compile(r"^Engine/Source/.*\.(?:cpp|h)$")


@dataclasses.dataclass(frozen=True)
class Signal:
    """A shape that already shipped once, plus the rule it would become."""

    id: str
    title: str
    scope: re.Pattern[str]
    pattern: re.Pattern[str]
    why: str
    rule: str
    waiver: str
    covered_by: str = ""


SIGNALS = (
    Signal(
        "manual-reflection",
        "hand-listed reflection registration",
        re.compile(r"^Engine/Source/.*\.cpp$"),
        re.compile(r"::__ensure_reflection_registered\s*\(|registerAssetRefJsonFacetNow\s*\("),
        "YA_REFLECT_END() already queues the type at static init; a manual list is a second truth (267adb67e)",
        "ban concrete-type registration calls in .cpp added lines",
        "ya-lint: allow-manual-reflection <reason>",
        "manual-reflection",
    ),
    Signal(
        "ui-attach",
        "per-node ui::attach in editor composition sites",
        re.compile(r"^Engine/Source/Applications/GameEditor/UI/(?:Sections|Tabs)/.*\.cpp$"),
        re.compile(r"\bui::attach\s*\("),
        "GUI-PROTO-01 declares the subtree offline and attaches once at the host (3de5ab873)",
        "ban ui::attach in Sections/Tabs added lines",
        "ya-lint: allow-ui-attach <reason>",
        "ui-attach",
    ),
    Signal(
        "const-cast",
        "const_cast in new code",
        CODE_SCOPE,
        re.compile(r"\bconst_cast\b"),
        "const_cast usually marks a seam whose ownership was not modeled",
        "warn on new const_cast; waive per line with a reason",
        "ya-lint: allow-const-cast <reason>",
    ),
    Signal(
        "catch-all",
        "swallowing catch (...)",
        CODE_SCOPE,
        re.compile(r"catch\s*\(\s*\.\.\.\s*\)"),
        "catch (...) turns a diagnosable failure into a silent one",
        "warn on catch (...); require a typed catch or an explicit log-and-rethrow",
        "ya-lint: allow-catch-all <reason>",
    ),
    Signal(
        "reinterpret-cast",
        "reinterpret_cast in new code",
        CODE_SCOPE,
        re.compile(r"\breinterpret_cast\b"),
        "reinterpret_cast hides an ABI/ownership assumption that a typed seam would name",
        "warn on new reinterpret_cast; review the seam instead of the cast",
        "ya-lint: allow-reinterpret-cast <reason>",
    ),
    Signal(
        "todo-owner",
        "TODO/FIXME without a tracker",
        CODE_SCOPE,
        re.compile(r"(?<![A-Za-z0-9_])(?:TODO|FIXME|HACK|XXX)(?![A-Za-z0-9_])"),
        "an untracked TODO is the escape hatch that lets a workaround ship",
        "",
        "",
        "todo-owner",
    ),
)


def scan(span: str):
    """One pass over the range's patches: commits, per-signal evidence, per-file churn."""
    text = git("log", "--format=%x01%H%x00%s", "-p", "--unified=0", "--no-color", span,
               "--", "Engine/Source", "Script", "Engine/Shader", ".githooks")
    commits: list[tuple[str, str]] = []
    hits: dict[str, list[tuple[str, str, str, str]]] = collections.defaultdict(list)
    touched: dict[str, set[str]] = collections.defaultdict(set)
    current: tuple[str, str] | None = None
    path = ""
    for raw in text.splitlines():
        match = HEADING.match(raw)
        if match:
            current = (match.group(1), match.group(2))
            commits.append(current)
            path = ""
            continue
        if raw.startswith("+++ b/"):
            path = raw[6:]
            if current is not None:
                touched[path].add(current[0])
            continue
        if raw.startswith("+") and not raw.startswith("+++") and current is not None and path:
            line = raw[1:]
            for signal in SIGNALS:
                if signal.scope.search(path) and signal.pattern.search(line):
                    hits[signal.id].append((current[0], current[1], path, line))
    return commits, hits, touched


def render(span: str, commits, hits, touched) -> str:
    lines: list[str] = []
    lines.append(f"lint candidates (known-shape index): {span} ({len(commits)} commit(s))")
    corrections = [commit for commit in commits if CORRECTION_SUBJECT.search(commit[1])]
    lines.append("")
    lines.append(f"corrections ({len(corrections)}):")
    if not corrections:
        lines.append("  none")
    for sha, subject in corrections[:12]:
        lines.append(f"  {sha[:9]} {subject}")
    if len(corrections) > 12:
        lines.append(f"  ... {len(corrections) - 12} more")
    lines.append("")
    lines.append("signals in added code (raw line match, comments included):")
    reported = 0
    for signal in SIGNALS:
        entries = hits.get(signal.id, [])
        if not entries:
            continue
        reported += 1
        files = {entry[2] for entry in entries}
        shas = {entry[0] for entry in entries}
        covered = bool(signal.covered_by) and signal.covered_by in RULES
        status = f"enforced by rule {signal.covered_by}" if covered else "NOT ENFORCED"
        lines.append(f"  {signal.id:18} {len(entries):4} hit(s) / {len(files)} file(s) / "
                     f"{len(shas)} commit(s)  {status}")
        lines.append(f"    shape:  {signal.title}")
        lines.append(f"    why:    {signal.why}")
        if covered:
            lines.append("    rule:   already covered; no action")
        else:
            lines.append(f"    rule:   {signal.rule}")
            lines.append(f"    waiver: {signal.waiver}")
        for sha, _subject, path, text in entries[:2]:
            lines.append(f"    e.g.    {sha[:9]} {path}: {text.strip()[:100]}")
    if not reported:
        lines.append("  none")
    lines.append("")
    churn = sorted(((len(shas), path) for path, shas in touched.items() if len(shas) >= 3),
                   reverse=True)[:8]
    lines.append("churn hotspots (>= 3 commits touch the same file):")
    if not churn:
        lines.append("  none")
    for count, path in churn:
        lines.append(f"  {count:3}x {path}")
    lines.append("")
    lines.append("recipe: add the rule to RULES with status=\"warn\" plus known-bad/known-good")
    lines.append("        cases; watch --rule-stats for a landing window; promote to block when")
    lines.append("        the hits are true positives and waivers are rare.")
    lines.append("")
    lines.append("note: the catalog is finite; unknown categories come from reading correction diffs")
    lines.append("      (protocol: .agents/skills/code-review/SKILL.md), not from this scan.")
    return chr(10).join(lines) + chr(10)


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description="Propose lint rules from a commit range.")
    parser.add_argument("range", nargs="?", default="main..HEAD", help="git range (default main..HEAD)")
    parser.add_argument("--out", help="also write the report to this path")
    args = parser.parse_args(argv)
    commits, hits, touched = scan(args.range)
    text = render(args.range, commits, hits, touched)
    sys.stdout.write(text)
    if args.out:
        Path(args.out).write_text(text, encoding="utf-8")
        print(f"wrote {args.out}", file=sys.stderr)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
