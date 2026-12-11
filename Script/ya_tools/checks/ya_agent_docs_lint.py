#!/usr/bin/env python3
"""Agent guidance structural lint: navigation, paths, frontmatter and size.

This does not validate prose semantics, current API symbols, backend capabilities
or the truth of verification claims. Supported entry/adaptor surfaces include root
instructions, plan/AGENTS.md, Cursor agents and GitHub Copilot instructions.

Checks (see `.agents/plan/agent-files-maintenance/plan.md`):
  1. Index coverage  - every skill dir / memory file is listed in its index
                       (`skills/AGENTS.md`, `memories/AGENTS.md`), and every
                       listed name still exists on disk.
  2. Link resolution - relative `*.md` links must resolve from the referring
                       file's own directory (also checks the root `AGENTS.md`
                       and `.agents/AGENTS.md` entry documents).
  3. Size budget     - `SKILL.md` and `references/*.md` stay within budget.
  4. Line-number refs - skills must not cite bare line numbers (rot fastest).
  5. Skill frontmatter - every `SKILL.md` carries `name:` + `description:`,
                       because that pair is what a skill catalog discovers.
  6. Memory reachability - a memory must be referenced from a routing surface
                       (a skill, the entry documents, `plan/AGENTS.md`).
                       Listed in the index but linked nowhere means it is only
                       found by reading the index front to back, which is how
                       entries rot in place.
  7. Script paths    - `Script/...` cited from a live document must exist.
                       Launcher renames (ya.py -> `ya`) leave commands that
                       look authoritative and fail on first paste.
  8. System python3  - a command example must not run a `Script/...` with the
                       bare system interpreter: this machine's `python3` is
                       Xcode 3.9 while the scripts need 3.12. Copy-pasteable
                       docs say `uv run --python 3.12 python ...`. Prose that
                       warns *against* the system interpreter is fine, and a
                       historical command may opt out with the marker
                       `docs-lint: allow-python3`.
  9. Entry budget    - the root `AGENTS.md` stays an entry point: total size
                       and per-section size. A topic dump there makes every
                       session pay for detail only one task needs.

Code-index pages additionally check source links and reachability from their
README entry, using the same link validator and size/line-reference rules.

`plan/` is exempt: it is a historical record by its own declaration
(`plan/AGENTS.md`), so stale paths there are by design.

Usage:
    uv run --python 3.12 python -m ya_tools.checks.ya_agent_docs_lint          # report violations
    uv run --python 3.12 python -m ya_tools.checks.ya_agent_docs_lint --quiet  # summary line only

Exit code 0 = clean; 1 = violations found.
"""

import itertools
import os
import re
import sys

from ya_tools.paths import REPO_ROOT  # the one path authority
from ya_tools import launch  # the one place this tooling records a child process
from ya_tools.log import log

ROOT = str(REPO_ROOT)
AGENT = os.path.join(ROOT, ".agents")
SKILLS = os.path.join(AGENT, "skills")
MEMORIES = os.path.join(AGENT, "memories")
CODE_INDEX = os.path.join(AGENT, "code-index")
# `architect/` is the one authority for design contracts; a dead link there points a reader
# at a rule that does not exist, so it is scanned and budgeted like a skill.
ARCHITECT = os.path.join(AGENT, "architect")
# `proposal/` states defects that are still live, so it is scanned like a skill instead of
# exempted like `plan/`: a dead link or launcher path there misleads whoever is about to
# decide whether the defect still applies.
PROPOSALS = os.path.join(AGENT, "proposal")
SKILLS_INDEX = os.path.join(SKILLS, "AGENTS.md")
MEMORIES_INDEX = os.path.join(MEMORIES, "AGENTS.md")
PLANS = os.path.join(AGENT, "plan")
PLANS_INDEX = os.path.join(PLANS, "INDEX.md")

# Size budget (plan.md §A2). Lines are the real measure of read burden;
# the byte ceiling only catches degenerate blobs (a single enormous line).
# It is deliberately loose for bytes because CJK prose is ~3 B/char, so a
# 200-line Chinese skill already exceeds an ASCII-tuned 12 KB.
MAX_LINES = 300
MAX_BYTES = 32 * 1024

# Files exempt from the size budget. Empty as of 2026-10-13 (batch A3 paid the
# debt down). Keep it empty: an entry here is a debt, not a permission. Exempt
# entries are still reported as warnings but do not fail the build, because an
# always-red check gets ignored; the fix is to split the file, not to add a row.
SIZE_EXEMPT: dict[str, str] = {}

# The root entry is read by every session, so its ceiling is a context budget,
# not a style preference. `c41873860` appended 70 lines of one-off Windows
# findings to it; every later session paid for that investigation before doing
# any work. Section caps catch the same mistake in smaller pieces.
ENTRY_MAX_LINES = 100
ENTRY_MAX_BYTES = 24 * 1024
ENTRY_SECTION_MAX_LINES = 24

# Staged rollout of the size budget: every progress.md above this threshold is
# today's debt, frozen at its current line count. A file may not grow past its
# allowance, and a file not listed here may not cross the threshold at all -- so
# the gate stops new monsters without demanding a big-bang rewrite of the ten
# that already exist. Someone splitting one should lower or delete its row.
PROGRESS_LINES_WARN = 300
PROGRESS_DEBT: dict[str, int] = {
    "opengl-backend": 5963,
    "gui-framework-editor-readiness": 1478,
    "rpg-prototype": 1003,
    "gui-invalidation-architecture": 774,
    "render-graph-layout-contract": 631,
    "reflection-runtime": 452,
    "render-roadmap": 372,
    "editor-screenshot": 359,
    "source-layout-subtraction": 357,
    "game-ui-script-framework": 329,
    # Frozen 2026-11-14: these lines are historical records; they get split when
    # the line is next executed, not as a standing cleanup debt.
    "gui-anchor-to-slot": 1393,
    "gui-framework-editor-runtime-refactor": 1092,
    "gui-style-system-convergence": 652,
    "render-application-boundary": 1390,
    "render-view-family": 1367,
}

# Directories that are historical records: links and paths there may be stale.
EXEMPT_PREFIXES = ("plan/",)

# Bare line-number citations in prose, e.g. "见 foo.cpp:123".
# Deliberately narrow: it matches a source-file path with a line suffix, which
# is the form that rots when code moves. It ignores prose about line counts
# ("不超过 300 行") and pasted tool output, which are not citations.
LINE_REF_RE = re.compile(r"[\w./-]+\.(?:h|cpp|cc|lua|json|slang):\d{2,5}\b")
# Markdown links to .md files.
MD_LINK_RE = re.compile(r"\]\(([^)\s]+\.md)(?:#[^)]*)?\)")
# Code maps also link to source files and directories.
LOCAL_LINK_RE = re.compile(r"\]\((<[^>]+>|[^()\s]+)\)")
# Backticked .md paths. Only those carrying a separator count as references:
# a bare `plan.md` in prose is an artifact name, not a link (plan/AGENTS.md
# defines plan.md/progress.md as generic artifact names).
CODE_PATH_RE = re.compile(r"`((?:\.{1,2}/|[\w.-]+/)[\w./-]*\.md)`")


def rel(path: str, base: str | None = None) -> str:
    if base is None:
        base = AGENT
    return os.path.relpath(path, base).replace(os.sep, "/")


def read(path: str) -> str:
    try:
        with open(path, encoding="utf-8", errors="replace") as stream:
            return stream.read()
    except OSError:
        return ""


def strip_code_blocks(text: str) -> str:
    """Drop fenced blocks: pasted tool output is not a citation and does not
    rot the way a prose reference to source location does."""
    return re.sub(r"```.*?```", "", text, flags=re.S)


def walk_md(base: str, skip_exempt: bool = True):
    for root, dirs, files in os.walk(base):
        dirs[:] = [d for d in dirs if not d.startswith(".")]
        for f in sorted(files):
            if not f.endswith(".md"):
                continue
            p = os.path.join(root, f)
            r = rel(p)
            if skip_exempt and r.startswith(EXEMPT_PREFIXES):
                continue
            yield p


# ---------------------------------------------------------------- index checks

def check_skill_index(violations: list[str]) -> None:
    disk = {
        d for d in os.listdir(SKILLS)
        if os.path.isdir(os.path.join(SKILLS, d)) and not d.startswith(".")
    }
    text = read(SKILLS_INDEX)
    # Two shapes are legitimate and both are parsed here: a bullet puts the name first
    # (`- `name`: ...`), a table puts the situation first and the name in the last cell.
    # The table is the preferred one -- a reader who does not already know the name can
    # only find a skill by what they are doing -- so the parser must not require the bullet.
    listed = set(re.findall(r"^- `([a-z0-9-]+)`", text, re.M))
    listed |= set(re.findall(r"^\|\s*[^|]+?\|\s*`([a-z0-9-]+)`\s*\|\s*$", text, re.M))

    for name in sorted(disk - listed):
        violations.append(f"index: skill `{name}` on disk but not in skills/AGENTS.md")
    for name in sorted(listed - disk):
        violations.append(f"index: skills/AGENTS.md lists `{name}` but no such directory")


def check_plan_index(violations: list[str]) -> None:
    """A plan directory the index never names is one nobody will maintain."""
    disk = {
        d for d in os.listdir(PLANS)
        if os.path.isdir(os.path.join(PLANS, d)) and d != "archive" and not d.startswith(".")
    }
    text = read(PLANS_INDEX)
    # Only the live tables count. The archived section lists directories that are gone by
    # design, so parsing it here would report every completed line as a missing directory.
    live = text.split("## 已收口")[0]
    listed = set(re.findall(r"^\|\s*`?([\w.-]+)/`?\s*\|", live, re.M))

    for name in sorted(disk - listed):
        violations.append(f"index: plan `{name}` on disk but not in plan/INDEX.md")
    for name in sorted(listed - disk):
        violations.append(f"index: plan/INDEX.md lists `{name}` but no such directory")


def check_memory_index(violations: list[str]) -> None:
    disk = {
        f for f in os.listdir(MEMORIES)
        if f.endswith(".md") and f != "AGENTS.md"
    }
    text = read(MEMORIES_INDEX)
    listed = set(re.findall(r"^- `\./([\w.-]+\.md)`", text, re.M))

    for name in sorted(disk - listed):
        violations.append(f"index: memory `{name}` on disk but not in memories/AGENTS.md")
    for name in sorted(listed - disk):
        violations.append(f"index: memories/AGENTS.md lists `{name}` but no such file")


# ------------------------------------------------- frontmatter / reachability

# A skill's identity for every loader that follows the Agent Skills convention
# is the frontmatter pair, not the directory name. Directory names predate the
# prefix and stay as they are; `name:` may carry a `ya-` namespace.
FRONTMATTER_RE = re.compile(r"\A---\r?\n(.*?)\r?\n---\r?\n", re.S)
NAME_PREFIXES = ("ya-",)

# Surfaces a reader actually arrives through: the entry documents and the
# skills they route into. `plan/` is a historical record, so a reference that
# exists only there does not make a memory reachable in practice.
ROUTING_SURFACES = (
    "AGENTS.md", "CLAUDE.md", ".agents/AGENTS.md", ".agents/plan/AGENTS.md",
    ".github/copilot-instructions.md",
)


def instruction_entries() -> list[str]:
    """Live entry documents and tool adapters, including optional host surfaces."""
    paths = [os.path.join(ROOT, entry) for entry in ROUTING_SURFACES]
    paths.extend(walk_md(os.path.join(ROOT, ".cursor", "agents")))
    return [path for path in paths if os.path.isfile(path)]


def live_documents(*, include_memories: bool = True) -> list[str]:
    paths = instruction_entries()
    bases = [SKILLS, os.path.join(AGENT, "agents"), PROPOSALS, ARCHITECT]
    if include_memories:
        bases.append(MEMORIES)
    for base in bases:
        paths.extend(walk_md(base))
    return sorted(set(paths))


def check_skill_frontmatter(violations: list[str]) -> None:
    for d in sorted(os.listdir(SKILLS)):
        path = os.path.join(SKILLS, d, "SKILL.md")
        if not os.path.isfile(path):
            continue
        m = FRONTMATTER_RE.match(read(path))
        if not m:
            violations.append(
                f"frontmatter: {rel(path)} has no frontmatter block; a skill "
                f"catalog cannot discover it"
            )
            continue
        block = m.group(1)
        name = re.search(r"^name:\s*(\S.*)$", block, re.M)
        desc = re.search(r"^description:\s*(\S.*)$", block, re.M)
        if not desc:
            violations.append(
                f"frontmatter: {rel(path)} has no `description:`; the catalog "
                f"has nothing to route on"
            )
        if not name:
            violations.append(f"frontmatter: {rel(path)} has no `name:`")
            continue
        declared = name.group(1).strip().strip("\"'")
        allowed = {d} | {f"{p}{d}" for p in NAME_PREFIXES}
        if declared not in allowed:
            violations.append(
                f"frontmatter: {rel(path)} declares name `{declared}` but "
                f"lives in `skills/{d}/` (allowed: {', '.join(sorted(allowed))})"
            )


def check_memory_reachability(violations: list[str]) -> None:
    """Every memory needs a pointer from somewhere a reader starts."""
    surfaces = [read(path) for path in live_documents(include_memories=False)]
    corpus = "\n".join(surfaces)

    for name in sorted(os.listdir(MEMORIES)):
        if not name.endswith(".md") or name == "AGENTS.md":
            continue
        if name in corpus:
            continue
        violations.append(
            f"memory: {name} is not referenced from any skill, entry document "
            f"or plan/AGENTS.md; link it where it belongs, fold it into a skill, "
            f"or retire it"
        )


# Commands are cited inside code fences, so this check deliberately does NOT
# strip them: a stale launcher path in a copy-pasteable command is worse than a
# stale prose reference. Scoped to `Script/` — the tree we own and rename.
# A path may be backticked alone or sit inside a backticked command line, so the
# search runs over backtick spans rather than over one exact shape.
BACKTICK_SPAN_RE = re.compile(r"`[^`]*`")
SCRIPT_PATH_RE = re.compile(r"(?<![\w./-])Script/[\w./-]+")


def check_script_paths(violations: list[str]) -> None:
    targets = live_documents()
    for path in targets:
        if not os.path.isfile(path):
            continue
        text = read(path)
        for span in BACKTICK_SPAN_RE.finditer(text):
            for m in SCRIPT_PATH_RE.finditer(span.group(0)):
                target = m.group(0)
                if target.endswith("/") or "<" in target or "*" in target:
                    continue
                if os.path.exists(os.path.join(ROOT, target)):
                    continue
                violations.append(
                    f"command: {rel(path)} cites `{target}` which does not "
                    f"exist; fix the command, do not leave a dead launcher path"
                )


# A bare system interpreter in a command example. The docs are copy-paste
# surfaces, and on the reference machine `python3` is Xcode's 3.9 while the
# scripts use 3.12-only syntax (PEP 701 f-strings), so such a command dies with
# SyntaxError on first paste. Command-scoped on purpose: prose explaining "do not
# use the system python3" is the reason this rule exists and must stay legal.
# A genuinely historical command opts out with the marker plus its reason on the
# same line, so the exemption is visible where the command is read.
BARE_PYTHON_RE = re.compile(r"(?<![\w.-])python3(?:\.\d+)?\s+(?:\./)?Script\b")
PYTHON3_ALLOW_MARK = "docs-lint: allow-python3"


def check_system_python(violations: list[str]) -> None:
    # Historical memories and plan topic pages keep their executed commands.
    targets = live_documents(include_memories=False)
    for path in targets:
        if not os.path.isfile(path):
            continue
        for i, line in enumerate(read(path).splitlines(), 1):
            if PYTHON3_ALLOW_MARK in line:
                continue
            m = BARE_PYTHON_RE.search(line)
            if not m:
                continue
            violations.append(
                f"python3: {rel(path, ROOT)}:{i} runs "
                f"`{m.group(0)}` with the system interpreter; use "
                f"`uv run --python 3.12 python <script> ...` instead"
            )


def check_entry_routing(violations: list[str]) -> None:
    """Entries must point to a canonical authority; this cannot detect prose duplication."""
    authorities = {os.path.join(ROOT, "AGENTS.md"),
                   os.path.join(ROOT, ".agents", "skills", "AGENTS.md")}
    for path in instruction_entries():
        text = read(path)
        targets = [m.group(1).strip("<>").split("#", 1)[0]
                   for m in LOCAL_LINK_RE.finditer(text)]
        targets += re.findall(r"`([^`\n]*AGENTS\.md)`|@([\w./-]*AGENTS\.md)", text)
        flattened = []
        for target in targets:
            if isinstance(target, tuple):
                flattened.extend(part for part in target if part)
            else:
                flattened.append(target)
        resolved = {os.path.normpath(os.path.join(base, target))
                    for target in flattened for base in (os.path.dirname(path), ROOT)}
        # The root must route to the index, not count itself as its own pointer.
        expected = authorities - {path}
        if not resolved.intersection(expected):
            violations.append(
                f"routing: {rel(path, ROOT)} has no pointer to root AGENTS.md "
                "or .agents/skills/AGENTS.md"
            )


def check_entry_budget(violations: list[str]) -> None:
    """The root entry must stay an entry: no topic-sized sections."""
    path = os.path.join(ROOT, "AGENTS.md")
    text = read(path)
    if not text:
        violations.append("entry: missing root AGENTS.md")
        return

    lines = text.splitlines()
    nbytes = len(text.encode("utf-8"))
    if len(lines) > ENTRY_MAX_LINES:
        violations.append(
            f"entry: root AGENTS.md is {len(lines)} lines > {ENTRY_MAX_LINES}; "
            f"it is an entry, not a topic page -- move the detail to a skill "
            f"reference and leave a pointer"
        )
    if nbytes > ENTRY_MAX_BYTES:
        violations.append(
            f"entry: root AGENTS.md is {nbytes} B > {ENTRY_MAX_BYTES}; "
            f"it is an entry, not a topic page -- move the detail to a skill "
            f"reference and leave a pointer"
        )

    in_fence = False
    sections: list[list] = []
    current: list | None = None
    for line in lines:
        stripped = line.lstrip()
        if stripped.startswith("```"):
            in_fence = not in_fence

        if not in_fence and line.startswith("## "):
            current = [line[3:].strip(), 1]
            sections.append(current)
        elif current is not None:
            current[1] += 1

    for name, count in sections:
        if count > ENTRY_SECTION_MAX_LINES:
            violations.append(
                f"entry: root AGENTS.md section `## {name}` is {count} lines > "
                f"{ENTRY_SECTION_MAX_LINES}; move the detail to a skill reference "
                f"and leave a pointer"
            )


# ----------------------------------------------------------- link / size checks

def check_file_links(path: str, violations: list[str], *, all_links: bool = False) -> None:
    text = read(path)
    pattern = LOCAL_LINK_RE if all_links else MD_LINK_RE
    refs = [m.group(1).strip("<>").split("#", 1)[0] for m in pattern.finditer(text)]
    refs += [m.group(1) for m in CODE_PATH_RE.finditer(text)]
    for target in refs:
        if not target or target.startswith(("http://", "https://", "mailto:")):
            continue
        absolute = os.path.isabs(target) or re.match(r"^[A-Za-z]:[/\\]", target)
        if all_links and absolute:
            violations.append(f"link: {rel(path)} uses an absolute path; use a doc-relative link")
            continue
        if not all_links and target.startswith("/"):
            continue
        # Existing docs also permit repository-relative paths. Code maps
        # require document-relative links so they work in a Markdown reader.
        candidates = [
            os.path.normpath(os.path.join(os.path.dirname(path), target)),
        ]
        if not all_links:
            candidates.append(os.path.normpath(os.path.join(ROOT, target)))
        if not any(os.path.exists(c) for c in candidates):
            violations.append(
                f"link: {rel(path)} references `{target}` (not found; "
                f"tried {'doc-relative' if all_links else 'doc-relative and repo-root'})"
            )


def check_code_index(violations: list[str]) -> None:
    """Check source links and follow module pages from the one entry point."""
    entry = os.path.join(CODE_INDEX, "README.md")
    if not os.path.isfile(entry):
        violations.append("code-index: missing code-index/README.md entry")
        return
    pages = {os.path.normpath(path) for path in walk_md(CODE_INDEX)}
    pending = [entry]
    reached: set[str] = set()
    while pending:
        path = pending.pop()
        if path in reached:
            continue
        reached.add(path)
        check_file_links(path, violations, all_links=True)
        for match in LOCAL_LINK_RE.finditer(read(path)):
            target = match.group(1).strip("<>").split("#", 1)[0]
            linked = os.path.normpath(os.path.join(os.path.dirname(path), target))
            if linked in pages and linked not in reached:
                pending.append(linked)
    for path in sorted(pages - reached):
        violations.append(f"code-index: {rel(path)} is unreachable from code-index/README.md")


def check_links(violations: list[str]) -> None:
    for path in live_documents():
        check_file_links(path, violations)


def check_sizes(violations: list[str], warnings: list[str]) -> None:
    for path in itertools.chain(walk_md(SKILLS), walk_md(CODE_INDEX), walk_md(ARCHITECT)):
        name = os.path.basename(path)
        r = rel(path)
        is_budgeted = (
            name == "SKILL.md" or "/references/" in "/" + r
            or path.startswith(CODE_INDEX + os.sep)
            or path.startswith(ARCHITECT + os.sep)
        )
        if not is_budgeted:
            continue
        text = read(path)
        lines = text.count("\n") + 1
        nbytes = len(text.encode("utf-8"))
        over = []
        if lines > MAX_LINES:
            over.append(f"{lines} lines > {MAX_LINES}")
        if nbytes > MAX_BYTES:
            over.append(f"{nbytes} B > {MAX_BYTES}")
        if not over:
            continue
        detail = f"{r} over budget ({', '.join(over)})"
        if r in SIZE_EXEMPT:
            warnings.append(f"size (debt, {SIZE_EXEMPT[r]}): {detail}")
        else:
            violations.append(f"size: {detail}; split into references/")


def check_memories_generated(violations: list[str]) -> None:
    """The memories index is generated; a hand edit shows up here as drift.

    Checking it from the generator itself keeps one definition of the format: this
    lint only relays the verdict, so the two cannot disagree about what is valid.
    """
    import subprocess

    gen = os.path.join(ROOT, "Script", "ya_tools", "checks", "ya_memories_index.py")
    if not os.path.isfile(gen):
        violations.append("memories: required index generator is missing")
        return
    r = launch.probe([sys.executable, "-m", "ya_tools.checks.ya_memories_index", "--check"],
                       capture_output=True, text=True)
    if r.returncode == 0:
        return
    for line in r.stdout.splitlines():
        if line.startswith("[memories] "):
            violations.append("memories: " + line[len("[memories] "):])
    if not any(v.startswith("memories: ") for v in violations):
        violations.append("memories: ya_memories_index.py --check failed")


def check_reference_reachability(violations: list[str]) -> None:
    """A reference nothing links to is invisible: SKILL.md is the only door.

    The loader convention is progressive disclosure -- a reader opens SKILL.md and
    follows what it names. A file under references/ that SKILL.md never mentions is
    therefore dead weight that still costs review attention every time it changes.
    """
    for d in sorted(os.listdir(SKILLS)):
        skill = os.path.join(SKILLS, d, "SKILL.md")
        refs = os.path.join(SKILLS, d, "references")
        if not os.path.isfile(skill) or not os.path.isdir(refs):
            continue
        text = read(skill)
        for f in sorted(os.listdir(refs)):
            if not f.endswith(".md"):
                continue
            if f not in text:
                violations.append(
                    f"reference: {d}/references/{f} is not named by its SKILL.md; "
                    f"link it or fold it in"
                )


def check_plan_progress(violations: list[str], warnings: list[str]) -> None:
    """progress.md is read as a summary, so its length is a ceiling, not a target."""
    plan = os.path.join(AGENT, "plan")
    if not os.path.isdir(plan):
        return
    for d in sorted(os.listdir(plan)):
        path = os.path.join(plan, d, "progress.md")
        if not os.path.isfile(path):
            continue
        lines = len(read(path).splitlines())  # same convention as `wc -l`, which is
        # what PROGRESS_DEBT was measured with; count("\n")+1 would be one higher
        # for every file that ends with a newline, i.e. all of them.
        allowance = PROGRESS_DEBT.get(d)
        if allowance is not None:
            if lines > allowance:
                violations.append(
                    f"progress: plan/{d}/progress.md grew to {lines} lines, past its frozen "
                    f"allowance of {allowance}; split it instead of appending"
                )
            elif lines > PROGRESS_LINES_WARN:
                warnings.append(
                    f"progress (debt): plan/{d}/progress.md is {lines} lines; split by period"
                )
        elif lines > PROGRESS_LINES_WARN:
            violations.append(
                f"progress: plan/{d}/progress.md is {lines} lines > {PROGRESS_LINES_WARN}; "
                f"keep the recent rounds and move the rest to progress-archive-YYYY-MM.md"
            )


def check_line_refs(violations: list[str]) -> None:
    for path in itertools.chain(walk_md(SKILLS), walk_md(PROPOSALS), walk_md(CODE_INDEX)):
        prose = strip_code_blocks(read(path))
        for i, line in enumerate(prose.splitlines(), 1):
            if LINE_REF_RE.search(line):
                violations.append(
                    f"line-ref: {rel(path)} cites a line number; "
                    f"use the symbol or path instead"
                )


def main() -> int:
    quiet = "--quiet" in sys.argv
    violations: list[str] = []
    warnings: list[str] = []

    check_skill_index(violations)
    check_plan_index(violations)
    check_memory_index(violations)
    check_skill_frontmatter(violations)
    check_memory_reachability(violations)
    check_script_paths(violations)
    check_system_python(violations)
    check_entry_routing(violations)
    check_entry_budget(violations)
    check_links(violations)
    check_code_index(violations)
    check_sizes(violations, warnings)
    check_memories_generated(violations)
    check_reference_reachability(violations)
    check_plan_progress(violations, warnings)
    check_line_refs(violations)

    if not quiet:
        for w in warnings:
            log("ya-agent-docs", w)
        for v in violations:
            log("ya-agent-docs", v)

    if violations:
        print(f"ya-agent-docs-lint: {len(violations)} violation(s)")
        return 1

    tail = f" ({len(warnings)} known debt)" if warnings else ""
    print(f"ya-agent-docs-lint: ok{tail}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
