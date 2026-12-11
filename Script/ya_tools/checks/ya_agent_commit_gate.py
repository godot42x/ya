#!/usr/bin/env python3
"""Structural commit checks: subject, verification attestation, docs, executable modes
and the counter-example rules on added source lines. A docs-only commit that revises a file the
previous commit already revised is refused: one edit is one commit, and two "docs" commits for
one alignment read as two goals that never happened.

--staged checks index paths and, when supplied, the proposed message. Documentation
lint reads the current checkout; it does not prove staged prose or capability claims.
--range audits messages and paths in existing commits. Independent docs changes are
valid goals and require no override. A Verified line records a rerunnable command
or an explicit exemption; this gate does not execute that command or verify its truth.

The source rules judge only lines a commit ADDS: new typedefs (the style rule bans them),
new TODO/FIXME without an issue/ticket/URL/handle (an untracked workaround), new public
headers the code index does not list (the next agent cannot find them, so it writes a
second one), hand-listed reflection registration in a .cpp (the type already registers
itself), and per-node ui::attach in the editor Sections/Tabs (GUI-PROTO-01 declares the
subtree and attaches once at the host). They are here because review is not the net that
catches these: review gets skipped on volume, and a rule that lives in prose has no exit
code.

Rule lifecycle (--list-rules, --rule-stats):

    incident -> add the rule with one known-bad and one known-good case, "warn" by default
    -> observe hits and waivers over a landing window -> promote to "block" when the hits
    are true positives and waivers are rare -> demote or retire when waivers outnumber hits.
    A shape that already shipped more than once and has a named counterexample may start at
    "block"; "warn" is for the shape that is still a hypothesis.

The self-test rejects a rule with no known-bad/known-good pair, no waiver, or no "why":
a rule that cannot be falsified is a preference, and a rule with no exit is a trap.

The discovery half is a review step, not a scanner: the code-review skill's "从纠正到规则"
reads correction diffs and proposes rules. ya_lint_candidates only indexes known shapes so
the catalog does not have to be remembered. The --range landing audit prints a one-line
pointer when a range contains corrections.

Deadlock guards:

    * every blocking rule offers an in-place waiver that carries a non-empty reason;
      the waiver appears in the diff, so review sees the exception without re-deriving it
    * only ADDED lines are judged, so a rule never re-litigates history it cannot fix
    * demoting a rule to "warn" is a one-line data change, not a code change -- a wrong
      rule can be corrected by a normal commit
    * --no-verify remains the documented last resort, and the --range landing audit still
      sees the commit that used it
    * `--worktree` is the row ./ya lint runs while editing: same RULES, same scanner, applied
      to `git add -A`, so the refusal is visible before the hook produces it
    * the gate runs outside the hook in ./ya lint --only commit-gate-selftest, so a broken
      gate can be diagnosed before it is asked to judge its own fix
"""

from __future__ import annotations

import argparse
import dataclasses
import os
import re
import sys
from pathlib import Path

from ya_tools.paths import REPO_ROOT  # the one path authority
from ya_tools import launch  # the one place this tooling records a child process

ROOT = REPO_ROOT
SUBJECT = re.compile(r"^\[[a-z0-9][a-z0-9/_.+-]*\] \S")
MAX_SUBJECT = 72
GUIDANCE_ENTRIES = ("AGENTS.md", "CLAUDE.md", ".github/copilot-instructions.md")
GUIDANCE_PREFIXES = (".agents/", ".cursor/agents/")

# Only Vulkan is built today. This is a message attestation, not execution proof.
CAPABILITY_PREFIXES = (
    "Engine/Shader/",
    "Engine/Source/Framework/RHI/",
    "Engine/Source/Framework/Render/Render2D/",
)
EXEMPT_LINE = re.compile(r"^Verified:[ \t]*exempt[ \t]+\S[^\r\n]*$", re.IGNORECASE | re.MULTILINE)
# Accept existing successful two-backend attestations without requiring GL in new ones.
VERIFIED_LINE = re.compile(
    r"^Verified:[ \t]*vulkan=(?P<command>\S[^\r\n]*?) +exit=0"
    r"(?:[ \t]*;[ \t]*gl=\S[^\r\n]*? +exit=0)?[ \t]*$",
    re.IGNORECASE | re.MULTILINE,
)


# Code that only one backend compiles. A default build does not compile these files at all, so a
# break in them passes every build and every gate run there -- it surfaces the next time someone
# builds that lane, which is how a shader-hash signature change broke the GL build for a day.
GL_ONLY_PREFIXES = (
    "Engine/Source/Framework/RHI/Backend/OpenGL/",
    "Engine/Source/Framework/RHI/ShaderGLSL/",
)
# Either attestation shape is fine: on its own, or appended to the Vulkan one. `exempt` is not --
# the GL build is a thing the author can run, and the whole point of this rule is that nothing else
# in the loop would notice.
GL_VERIFIED_LINE = re.compile(r"^Verified:[^\r\n]*?[; \t]gl=\S[^\r\n]*?[ \t]+exit=0",
                               re.IGNORECASE | re.MULTILINE)


def git(*args: str) -> str:
    out = launch.probe(["git", *args], cwd=ROOT, capture_output=True, text=True)
    if out.returncode != 0:
        raise SystemExit(f"commit gate: git {' '.join(args)} failed: {out.stderr.strip()}")
    return out.stdout


#: Two consecutive docs-only commits that revise the same file are one edit split in half. A
#: stated reason is allowed when they are genuinely independent goals.
DOCS_REPEAT_WAIVER = re.compile(r"^Git:[ \t]*allow-docs-repeat[ \t]+\S[^\r\n]*$", re.IGNORECASE | re.MULTILINE)

#: The same rule for the message itself: a command line in the body is where the host path leaked.
ABSOLUTE_PATH_WAIVER = re.compile(r"^Git:[ \t]*allow-absolute-path[ \t]+\S[^\r\n]*$", re.IGNORECASE | re.MULTILINE)


def parent_commit_paths() -> list[str]:
    """Files the previous commit changed; empty for the first commit of a repository."""
    out = launch.probe(["git", "diff-tree", "--no-commit-id", "--name-only", "-r", "HEAD"],
                       cwd=ROOT, capture_output=True, text=True)
    if out.returncode != 0:
        return []
    return [path for path in out.stdout.splitlines() if path]


def check_absolute_message(message: str) -> list[str]:
    """Refuse a host-specific absolute path in a commit message.

    A `Verified:` command line is the usual carrier: `cd /Users/<name>/...` records the machine that
    wrote the commit and runs nowhere else. The body names the workspace root instead and says the
    platform in prose, which is the part that actually helps the next run.
    """
    match = ABSOLUTE_HOME.search(message)
    if match is None or ABSOLUTE_PATH_WAIVER.search(message):
        return []
    return [
        "the message names a host-specific absolute path (" + match.group(0) + "): use"
        " ${workspace_root} (or a repository-relative path) and say the platform in prose; a line"
        " that must name a host may add `Git: allow-absolute-path <reason>`",
    ]


def check_docs_repeat(staged_paths: list[str], previous_paths: list[str], message: str) -> list[str]:
    """Refuse a second docs-only commit that revises a file the previous commit already revised.

    Two commits that only touch `.md` files and overlap are one edit split in half: the second
    belongs in the first (amend / rebase). A linear history showing two "docs" commits for one
    alignment reads as two goals that never happened, which is why this is a rule and not a
    preference. An unrelated docs commit after another one is fine -- only the overlap matters.
    """
    if not staged_paths or any(not path.endswith(".md") for path in staged_paths):
        return []
    if not previous_paths or any(not path.endswith(".md") for path in previous_paths):
        return []
    overlap = sorted(set(staged_paths) & set(previous_paths))
    if not overlap:
        return []
    if DOCS_REPEAT_WAIVER.search(message):
        return []
    return [
        "the previous commit already changed " + ", ".join(overlap) + " and this commit only"
        " changes docs: fold this edit into that commit (amend or rebase) instead of adding a"
        " second docs commit; if they are genuinely independent goals, say so with"
        " `Git: allow-docs-repeat <reason>`",
    ]


def gate_issues(*groups: list[str]) -> list[Issue]:
    """Wrap gate-wide findings (message, docs, entry points) as issues with no rule row."""
    return [("", message) for group in groups for message in group]


def rule_status(rule: str) -> str:
    return RULES[rule].status if rule in RULES else "block"


def split_issues(issues: list[Issue]) -> tuple[list[Issue], list[Issue]]:
    blocking = [issue for issue in issues if rule_status(issue[0]) == "block"]
    warnings = [issue for issue in issues if rule_status(issue[0]) != "block"]
    return blocking, warnings


def print_warnings(warnings: list[Issue]) -> None:
    if not warnings:
        return
    print("commit gate: warnings (not blocking; see --list-rules):", file=sys.stderr)
    for rule, message in warnings:
        print(f"  ! [{rule}] {message}", file=sys.stderr)
    print("", file=sys.stderr)


def report(problems: list[Issue], paths: list[str], subject: str) -> None:
    print("commit gate: refusing this commit.\n", file=sys.stderr)
    for rule, problem in problems:
        prefix = f"[{rule}] " if rule else ""
        print(f"  - {prefix}{problem}", file=sys.stderr)
    print(f"\n  subject: {subject or '(empty)'}", file=sys.stderr)
    print(f"  paths:   {len(paths)} file(s)", file=sys.stderr)
    for path in paths[:8]:
        print(f"           {path}", file=sys.stderr)
    if len(paths) > 8:
        print(f"           ... {len(paths) - 8} more", file=sys.stderr)


def check_message(message: str) -> list[str]:
    problems: list[str] = []
    first = message.strip().splitlines()[0] if message.strip() else ""
    # A literal backslash-n written into a one-line message leaves the whole body in the
    # subject; the history is full of them and they read as a wall in every log view.
    subject = first.split("\\n")[0]
    if "\\n" in first:
        problems.append("the subject contains a literal backslash-n; write a real multi-line body")
    if not SUBJECT.match(subject):
        problems.append("subject must read [module] message (see AGENTS.md Git section)")
    if len(subject) > MAX_SUBJECT:
        problems.append(f"subject is {len(subject)} characters; keep it at most {MAX_SUBJECT}")
    return problems


def touches_capability_surface(paths: list[str]) -> bool:
    return any(p.startswith(CAPABILITY_PREFIXES) and not p.endswith(".md") for p in paths)


def capability_paths(paths: list[str]) -> list[str]:
    return [p for p in paths if p.startswith(CAPABILITY_PREFIXES) and not p.endswith(".md")]


def only_gl(paths: list[str]) -> bool:
    """True when every capability file in the commit is compiled by the GL backend alone."""
    files = capability_paths(paths)
    return bool(files) and all(p.startswith(GL_ONLY_PREFIXES) for p in files)


def check_capability_verification(paths: list[str], message: str) -> list[str]:
    """Check the shape of a Vulkan attestation; commands are not executed here."""
    if not capability_paths(paths):
        return []
    # A commit that only touches GL-only code has no Vulkan side to attest: demanding one would
    # train authors to write `exempt`, which is the habit this gate exists to prevent.
    if only_gl(paths):
        return []
    if EXEMPT_LINE.search(message):
        return []
    match = VERIFIED_LINE.search(message)
    if match and not re.search(r"\bexit=\S+", match.group("command")):
        return []
    return [
        "GPU resource changes need a rerunnable Vulkan verification attestation:",
        "    Verified: vulkan=<command> exit=0",
        "or an explicit exemption: `Verified: exempt <reason>`.",
        "The gate checks message syntax only. Run the command and retain its evidence.",
    ]


def check_gl_verification(paths: list[str], message: str) -> list[str]:
    """GL-only code needs evidence from the GL build, which nothing else in this loop checks.

    A Vulkan attestation says the other lane is fine; it cannot say this file compiles, because the
    default build never compiles it. `Verified: exempt` is refused on purpose: the GL build is
    runnable, and accepting an exemption here would restore the blind spot this rule closes.
    """
    if not any(p.startswith(GL_ONLY_PREFIXES) and not p.endswith(".md") for p in paths):
        return []
    if GL_VERIFIED_LINE.search(message):
        return []
    return [
        "GL-only backend code needs a GL-build verification attestation:",
        "    Verified: gl=<command built and run in a GL-only tree> exit=0",
        "    (a combined `Verified: vulkan=... exit=0; gl=... exit=0` satisfies both)",
        "The default build does not compile these files, so no other gate can see a break in them,",
        "and `Verified: exempt` does not apply: the GL build is runnable.",
    ]


def lint_docs(paths: list[str]) -> list[str]:
    if not any(p in GUIDANCE_ENTRIES or p.startswith(GUIDANCE_PREFIXES) for p in paths):
        return []
    # -m, not a path: the lint is part of this installed package and imports ya_tools.paths, so a
    # bare file invocation would put its own directory on sys.path and fail before it scanned.
    out = launch.probe([sys.executable, "-m", "ya_tools.checks.ya_agent_docs_lint"],
                         cwd=ROOT, capture_output=True, text=True)
    if out.returncode == 0:
        return []
    detail = [line for line in (out.stdout + out.stderr).splitlines()
              if line.strip() and "progress (debt):" not in line and not line.startswith("[ya] ")]
    return ["agent guidance structural lint failed (current checkout):", *(detail[:12] or ["see output"])]


# Paths git has to be able to execute directly. An entry point is documented as a command
# ("Script/agent/ya_build.py TrayMonitor"), so the bit has to be in the index: the worktree
# bit is not what a clone receives. Since the scripts moved to Python the suffixes are the
# ones an interpreter may be asked to run, not just shell.
EXEC_DIRS = ("Script/agent/",)
EXEC_SUFFIXES = (".py", ".sh")
EXEC_DIRS_WHOLE = (".githooks/",)
EXEC_MODE = "100755"


def is_entry_point(path: str) -> bool:
    if path.startswith(EXEC_DIRS_WHOLE):
        return True
    return path.startswith(EXEC_DIRS) and path.endswith(EXEC_SUFFIXES)


def check_entry_points() -> list[str]:
    problems: list[str] = []
    for line in git("ls-files", "-s").splitlines():
        meta, _, path = line.partition("\t")
        fields = meta.split()
        if len(fields) < 3 or not is_entry_point(path):
            continue
        if fields[0] != EXEC_MODE:
            problems.append(f"{path} is {fields[0]} in the index (fix: git update-index --chmod=+x {path})")
    return problems


MESSAGE_OVERRIDE: list[str] = []


def read_commit_message() -> str:
    # A tool or a test names the message explicitly; the hook falls back to what git wrote.
    if MESSAGE_OVERRIDE:
        return MESSAGE_OVERRIDE[0]
    candidates = []
    common = git("rev-parse", "--git-common-dir").strip()
    if common:
        candidates.append(Path(common) / "COMMIT_EDITMSG")
    override = os.environ.get("GIT_INDEX_FILE")
    if override:
        candidates.insert(0, Path(override).with_name("COMMIT_EDITMSG"))
    for candidate in candidates:
        if candidate.exists():
            return candidate.read_text(encoding="utf-8", errors="replace")
    return ""


# ---- counter-example rules, judged on the lines a commit ADDS -------------------
# Each rule is here because the same defect shipped and was caught by review instead of by
# a check: a typedef the style rule bans, a TODO that justified a workaround with nobody
# owning it, and a public header that duplicated a capability because nothing told the next
# agent the first one existed. They read the diff, not the tree, so legacy lines are never
# re-litigated; and they run on both paths -- the commit-msg hook (--staged) and the audit
# of main..HEAD (--range) -- because a clone without the hook, or a --no-verify commit,
# must still fail before it lands.
SOURCE_ROOTS = ("Engine/Source/",)
SOURCE_SUFFIXES = (".h", ".hpp", ".hxx", ".cpp", ".cc", ".inl")
SOURCE_SKIP = ("/ThirdParty/", "/Generated/", "/build/", "/.cache/")
PUBLIC_HEADER = re.compile(r"^Engine/Source/Framework/[^/]+/0_include/.+\.(?:h|hpp)$")
TYPEDEF = re.compile(r"(?<![A-Za-z0-9_])typedef\b")
TODO_MARK = re.compile(r"(?<![A-Za-z0-9_])(TODO|FIXME|HACK|XXX)(?![A-Za-z0-9_])")
# A TODO is an escape hatch unless it names who pays for it: an issue, a ticket, a URL or
# a handle. "TODO(user)" is deliberately not accepted -- "user" owns nothing.
TODO_OWNER = re.compile(r"\(\s*(?:#[0-9]+|[A-Z][A-Z0-9]+-[0-9]+|https?://[^)\s]+|@[A-Za-z0-9_.-]+)\s*\)")
INDEX_EXEMPT = re.compile(r"^Index:[ \t]*exempt[ \t]+\S[^\r\n]*$", re.IGNORECASE | re.MULTILINE)
# A concrete-type registration call is a manual second truth: YA_REFLECT_END() already
# queues the type at static init. The generic wrapper in a header (RefT::...) is the seam
# that keeps reflection usable from templates; only .cpp call sites are judged.
MANUAL_REFLECTION = re.compile(r"::__ensure_reflection_registered\s*\(|registerAssetRefJsonFacetNow\s*\(")
# GUI-PROTO-01: a subtree is declared offline and attached once at the host boundary.
# Editor Sections/Tabs are composition sites, where attach-per-node shipped once (3de5ab873).
UI_ATTACH = re.compile(r"\bui::attach\s*\(")
UI_ATTACH_SCOPES = ("Engine/Source/Applications/GameEditor/UI/Sections/",
                    "Engine/Source/Applications/GameEditor/UI/Tabs/")
# Landing-audit note: a subject that reads like a correction is where a rule is born.
CORRECTION_SUBJECT = re.compile(
    r"\b(fix|fixed|fixes|revert|rework|refine|polish|again|leak|stale|dirty|regress|broken|wrong)\b"
    r"|修复|纠正|回退|返工|修正|补齐|补上|错|漏",
    re.IGNORECASE,
)


@dataclasses.dataclass(frozen=True)
class Rule:
    """One counter-example rule, with the evidence needed to keep or retire it.

    status is the deadlock valve: "warn" prints the same finding but does not refuse the
    commit. Demoting a rule is a one-line data change, so a wrong rule can be corrected by
    a normal commit instead of trapping the next person behind --no-verify.

    why is the incident or decision the rule exists for; a rule without one is a preference,
    not a lesson. waiver is the in-place escape the rule must offer -- a blocking rule with
    no waiver is an unbreakable lock, and is rejected by the self-test.
    """

    id: str
    title: str
    status: str
    since: str
    why: str
    waiver: str


#: Physical paths belong to the VFS wrapper; see CORE-IO-01. The whole-repo scan
#: (check_vfs_file_io) already owns the pattern table and the layer allowlist, so this rule
#: imports both instead of keeping a second copy that would drift.
from ya_tools.checks.check_vfs_file_io import (OWNERS as VFS_OWNERS, PATTERNS as VFS_PATTERNS,
                                                PROBE_PATTERNS as VFS_PROBE_PATTERNS)

#: Both tables: a new line that *writes*, opens raw, or probes a path it resolved itself is
#: the same leak. The whole-repo check reports probes without failing them (a regex cannot
#: tell an already-translated path from a raw one); judging only ADDED lines can, because the
#: waiver is right there.
VFS_ALL_PATTERNS = VFS_PATTERNS + VFS_PROBE_PATTERNS

VFS_EXEMPT = "vfs-exempt:"

#: An object address invented from a numeric literal. Narrow on purpose: `reinterpret_cast<T*>(ptr)`
#: is how real storage is reinterpreted (RenderDoc's API, lock-free slots), and a rule that banned
#: that would be a rule about style. Manufacturing a pointer OUT OF AN INTEGER is the shape that
#: only passes because nothing dereferences it.
FABRICATED_POINTER = re.compile(r"reinterpret_cast\s*<\s*[A-Za-z_][A-Za-z0-9_:]*\s*\*\s*>\s*\(\s*(?:0[xX][0-9a-fA-F]+|[0-9]+)\s*\)")

#: A POSIX or Windows home path: host-specific, names an owner, and runs nowhere else.
ABSOLUTE_HOME = re.compile(r"(?<![\w/])(?:/(?:Users|home)/[A-Za-z0-9._-]+|[A-Za-z]:[/\\\\]Users[/\\\\][A-Za-z0-9._-]+)")

RULES: dict[str, Rule] = {
    "vfs-bypass": Rule(
        "vfs-bypass", "no new physical-path file IO", "block", "2026-11-27",
        "a path may spell a mount, resolve against the working root or live inside a package;"
        " a raw stream, a std::filesystem call or stb's filename API skips that resolution and"
        " writes somewhere else without an assertion",
        "ya-lint: allow-vfs <reason>",
    ),
    "typedef": Rule(
        "typedef", "no new typedef", "block", "2026-11-17",
        "the C++ style rule bans typedef; aliases use using",
        "ya-lint: allow-typedef <reason>",
    ),
    "todo-owner": Rule(
        "todo-owner", "TODO/FIXME must name an owner", "block", "2026-11-17",
        "an untracked TODO is the escape hatch that lets a workaround ship",
        "ya-lint: allow-todo <reason>",
    ),
    "code-index": Rule(
        "code-index", "new public header must be in the code index", "block", "2026-11-17",
        "an unregistered capability is invisible, so the next agent builds a second one",
        "Index: exempt <reason>",
    ),
    "manual-reflection": Rule(
        "manual-reflection", "no hand-listed reflection registration in .cpp", "block", "2026-11-17",
        "YA_REFLECT_END() queues the type at static init; a manual list is a second truth (267adb67e)",
        "ya-lint: allow-manual-reflection <reason>",
    ),
    "absolute-paths": Rule(
        "absolute-paths", "no host-specific absolute paths", "block", "2026-12-08",
        "a path like /Users/<name>/... or C:/Users/<name>/... names a host and its owner and runs nowhere else; the unpushed history carried the same path in its Verified lines",
        "ya-lint: allow-absolute-path <reason>",
    ),
    "fabricated-pointer": Rule(
        "fabricated-pointer", "no object address built from an integer literal", "block", "2026-12-09",
        "RenderAPISwitchTest passed a reinterpret_cast<CommandBuffer*>(1) to the frame pool: it was green"
        " only because nothing dereferenced it, and the next change to what the pool does with its buffer"
        " would have crashed a test that claimed to cover the boundary",
        "ya-lint: allow-fabricated-pointer <reason>",
    ),
    "ui-attach": Rule(
        "ui-attach", "no ui::attach in editor Sections/Tabs", "block", "2026-11-17",
        "GUI-PROTO-01 declares a subtree and attaches once at the host; attach-per-node shipped (3de5ab873)",
        "ya-lint: allow-ui-attach <reason>",
    ),
}

# (rule id, message); an empty id is a gate-wide rule with no waiver and no stats row.
Issue = tuple[str, str]


def is_source_candidate(path: str) -> bool:
    if not path.startswith(SOURCE_ROOTS):
        return False
    if any(part in path for part in SOURCE_SKIP):
        return False
    return path.endswith(SOURCE_SUFFIXES)


def added_lines(diff: str) -> list[tuple[int, str]]:
    """(line number in the new file, text) for every added line of a git diff -U0.

    Only added lines are judged: an unchanged typedef is history, not something this
    commit introduces, and re-reporting it would make the rule unfixable in one commit.
    """
    lines: list[tuple[int, str]] = []
    new_line = 0
    for raw in diff.splitlines():
        if raw.startswith("@@"):
            match = re.search(r"\+(\d+)(?:,\d+)?\s+@@", raw)
            if match:
                new_line = int(match.group(1))
            continue
        if raw.startswith("+++"):
            continue
        if raw.startswith("+"):
            lines.append((new_line, raw[1:]))
            new_line += 1
        elif raw.startswith(" "):
            new_line += 1
    return lines


def allow_marker(lines: list[tuple[int, str]], index: int, marker: str) -> bool:
    """A rule may be waived in place, for that line only, with a reason on the same line
    or the one above. The marker is the one thing review can see without re-deriving the
    rule, so it must carry a non-empty reason."""
    for position in (index, index - 1):
        if position < 0:
            continue
        text = lines[position][1]
        found = text.find(marker)
        if found >= 0 and text[found + len(marker):].strip(" \t:;?/") != "":
            return True
    return False


def scan_source_lines(path: str, lines: list[tuple[int, str]]) -> list[Issue]:
    problems: list[Issue] = []
    # The wrapper layer is allowed to reach the filesystem: that is its job (CORE-IO-01).
    may_touch_physical = path in VFS_OWNERS
    for index, (lineno, text) in enumerate(lines):
        # A typedef mentioned inside a comment is prose, not a declaration.
        code = "" if text.lstrip().startswith(("//", "/*", "*")) else text.split("//", 1)[0]
        if not may_touch_physical and not allow_marker(lines, index, "ya-lint: allow-vfs") \
                and VFS_EXEMPT not in text \
                and (index == 0 or VFS_EXEMPT not in lines[index - 1][1]):
            for what, pattern in VFS_ALL_PATTERNS:
                if pattern.search(code):
                    problems.append(("vfs-bypass",
                        path + ":" + str(lineno) + ": " + what + " reaches a physical path; use"
                        " VirtualFileSystem (translatePath/saveToFile/statPath/listDirectory/...)"
                        " -- a line that genuinely cannot may add 'ya-lint: allow-vfs <reason>'"))
                    break
        if ABSOLUTE_HOME.search(code) and not allow_marker(lines, index, "ya-lint: allow-absolute-path"):
            problems.append(("absolute-paths",
                path + ":" + str(lineno) + ": host-specific absolute path; name the workspace root"
                " (${workspace_root}) or the repository-relative path instead -- a line that must"
                " name a host may add 'ya-lint: allow-absolute-path <reason>'"
            ))
        if FABRICATED_POINTER.search(code) and not allow_marker(lines, index, "ya-lint: allow-fabricated-pointer"):
            problems.append(("fabricated-pointer",
                path + ":" + str(lineno) + ": an object address built from an integer literal; construct the"
                " real object (a stand-in sink is usually enough) -- a line that genuinely needs the address"
                " may add 'ya-lint: allow-fabricated-pointer <reason>'"))
        if TYPEDEF.search(code) and not allow_marker(lines, index, "ya-lint: allow-typedef"):
            problems.append(("typedef",
                path + ":" + str(lineno) + ": new typedef; use 'using' (a C header mirror that must "
                "keep the C spelling may add 'ya-lint: allow-typedef <reason>' on this line)"
            ))
        if TODO_MARK.search(text) and not TODO_OWNER.search(text) \
                and not allow_marker(lines, index, "ya-lint: allow-todo"):
            problems.append(("todo-owner",
                path + ":" + str(lineno) + ": TODO/FIXME without an owner; write 'TODO(#123): ...', "
                "'TODO(PROJ-123): ...' or 'TODO(https://...): ...' so the workaround has a tracker "
                "instead of relying on review"
            ))
        if path.endswith(".cpp") and MANUAL_REFLECTION.search(code) \
                and not allow_marker(lines, index, "ya-lint: allow-manual-reflection"):
            problems.append(("manual-reflection",
                path + ":" + str(lineno) + ": hand-listed reflection registration; YA_REFLECT_END() "
                "already queues the type at static init, so this list is a second truth (a generic "
                "template wrapper lives in a header, not at a concrete .cpp call site)"
            ))
        if path.startswith(UI_ATTACH_SCOPES) and UI_ATTACH.search(code) \
                and not allow_marker(lines, index, "ya-lint: allow-ui-attach"):
            problems.append(("ui-attach",
                path + ":" + str(lineno) + ": ui::attach per node assembles the tree imperatively; "
                "build the subtree with .child()/.children()/ui::compound and attach once at the host"
            ))
    return problems


def code_index_text() -> str:
    base = ROOT / ".agents" / "code-index"
    chunks: list[str] = []
    if base.is_dir():
        for page in sorted(base.rglob("*.md")):
            try:
                chunks.append(page.read_text(encoding="utf-8", errors="replace"))
            except OSError:
                continue
    return "\n".join(chunks)


def new_public_header_problems(paths: list[str], message: str) -> list[Issue]:
    """A new public header is a new capability surface. If the code index does not know
    it, the next agent cannot find it and writes a second one -- the wheel-reinvention
    loop this repository has already paid for."""
    headers = [path for path in paths if PUBLIC_HEADER.match(path)]
    if not headers or INDEX_EXEMPT.search(message):
        return []
    index = code_index_text()
    problems: list[Issue] = []
    for path in headers:
        if path in index:
            continue
        problems.append(("code-index",
            path + ": new public header is not listed in .agents/code-index; add a row to the "
            "module page so the next agent finds this capability before writing another "
            "(an intentional exception takes 'Index: exempt <reason>' in the message)"
        ))
    return problems


def _renamed_paths(args: list[str]) -> set[str]:
    """Paths that moved without editing. A rename re-lints nothing: the content is
    byte-identical, so 'new public header' and added-line rules would fire on files
    nobody touched (a directory rename would otherwise look like 600 new headers)."""
    names: set[str] = set()
    for line in git(*args, "--name-status", "-M", "--diff-filter=R").splitlines():
        parts = line.split("\t")
        if len(parts) >= 3 and parts[0].startswith("R"):
            names.add(parts[2])
    return names


def _added_paths(args: list[str]) -> list[str]:
    paths: list[str] = []
    for line in git(*args, "--name-status", "-M", "--diff-filter=A").splitlines():
        parts = line.split("\t")
        if len(parts) >= 2 and parts[0] == "A":
            paths.append(parts[1])
    return paths


def check_staged_sources(paths: list[str], message: str) -> list[Issue]:
    problems: list[Issue] = []
    renamed = _renamed_paths(["diff", "--cached"])
    for path in paths:
        if path in renamed or not is_source_candidate(path):
            continue
        problems += scan_source_lines(path, added_lines(git("diff", "--cached", "-U0", "--no-color", "--", path)))
    problems += new_public_header_problems(_added_paths(["diff", "--cached"]), message)
    return problems


def check_worktree_sources(message: str = "") -> list[Issue]:
    """Judge what this checkout would commit with `git add -A`, before anything is staged.

    `git diff HEAD` covers staged and unstaged edits alike; untracked source files are read
    whole because every line in them is new. This is the same scanner and the same RULES the
    commit hook runs -- `./ya lint --only commit-gate` is an early refusal, not a second set
    of rules that can drift from the one that actually lands.
    """
    problems: list[Issue] = []
    renamed = _renamed_paths(["diff", "HEAD"])
    tracked = [p for p in git("diff", "HEAD", "--name-only").splitlines() if p]
    for path in tracked:
        if path in renamed or not is_source_candidate(path):
            continue
        problems += scan_source_lines(
            path, added_lines(git("diff", "HEAD", "-U0", "--no-color", "--", path))
        )
    untracked = [p for p in git("ls-files", "--others", "--exclude-standard").splitlines()
                 if p and is_source_candidate(p)]
    for path in untracked:
        try:
            text = (ROOT / path).read_text(encoding="utf-8", errors="replace")
        except OSError as error:
            problems.append(("", f"{path}: cannot read untracked source: {error}"))
            continue
        problems += scan_source_lines(path, list(enumerate(text.splitlines(), start=1)))
    problems += new_public_header_problems(_added_paths(["diff", "HEAD"]) + untracked, message)
    return problems


def check_commit_sources(sha: str, message: str) -> list[Issue]:
    paths = [p for p in git("show", "--name-only", "--format=", sha).splitlines() if p]
    problems: list[Issue] = []
    renamed = _renamed_paths(["show", "--format=", sha])
    for path in paths:
        if path in renamed or not is_source_candidate(path):
            continue
        problems += scan_source_lines(
            path, added_lines(git("show", "--format=", "--unified=0", "--no-color", sha, "--", path))
        )
    problems += new_public_header_problems(_added_paths(["show", "--format=", sha]), message)
    return problems


def list_rules() -> int:
    """Print the rule table: the one place a rule's lifecycle is visible."""
    print("commit gate rules (block refuses the commit; warn reports only):")
    for rule in RULES.values():
        print(f"  {rule.id:<12} {rule.status:<5} since {rule.since}  {rule.title}")
        print(f"               why:    {rule.why}")
        print(f"               waiver: {rule.waiver}")
    print()
    print("evolution: incident -> add the rule (warn by default; block when the same shape")
    print("           already shipped more than once) with a known-bad/known-good pair ->")
    print("           --rule-stats over a window -> promote when hits are true positives and")
    print("           waivers are rare -> retire when waivers outnumber hits.")
    print("deadlock:  every block rule carries a waiver with a reason; only ADDED lines are judged;")
    print("           demoting to warn is a one-line data change, not a code change; --no-verify is")
    print("           the last resort and the --range landing audit still sees that commit.")
    print()
    print("proposals: review a range's correction diffs (code-review skill, 从纠正到规则);")
    print("           ya_lint_candidates <range> indexes known shapes -- it cannot discover")
    print("           categories it was not told about.")
    return 0


def rule_stats(span: str) -> int:
    """Hits and waivers per rule over a span -- the promotion/retirement signal.

    Counted from history on demand, not from a side table: a second state file would drift
    from the commits it describes. Keep the span small (the default is the landing window).
    """
    hits = {rule_id: 0 for rule_id in RULES}
    waivers = {rule_id: 0 for rule_id in RULES}
    commits = 0
    for line in git("log", "--format=%H%x00%s", span).splitlines():
        if "\x00" not in line:
            continue
        sha = line.split("\x00", 1)[0]
        commits += 1
        message = git("log", "-1", "--format=%B", sha)
        for rule, _message in check_commit_sources(sha, message):
            if rule in hits:
                hits[rule] += 1
        for rule in RULES.values():
            marker = rule.waiver.split("<")[0].strip()
            if marker.startswith("Index:") and INDEX_EXEMPT.search(message):
                waivers[rule.id] += 1
    # Code waivers are markers on added lines; one pass over the patch text.
    patch = git("log", "--format=", "-p", "--no-color", span)
    for raw in patch.splitlines():
        if not raw.startswith("+") or raw.startswith("+++"):
            continue
        for rule in RULES.values():
            marker = rule.waiver.split("<")[0].strip()
            if not marker.startswith("Index:") and marker in raw:
                waivers[rule.id] += 1
    print(f"rule stats over {span}: {commits} commit(s)")
    print(f"  {'rule':<12} {'status':<6} {'hits':>5} {'waivers':>8}  verdict")
    for rule in RULES.values():
        hit, waived = hits[rule.id], waivers[rule.id]
        if hit == 0 and waived == 0:
            verdict = "no data (keep observing)"
        elif waived >= hit:
            verdict = "candidate: demote or retire"
        else:
            verdict = "keep"
        print(f"  {rule.id:<12} {rule.status:<6} {hit:>5} {waived:>8}  {verdict}")
    return 0


def run_staged() -> int:
    """Judge the index about to be committed, and the message when one was supplied.

    An EMPTY diff is still a commit -- git commit --allow-empty makes one -- so the subject rule
    applies to it. Message-without-paths used to return 0 before check_message ran, which made
    every message rule skippable by staging nothing.

    The message is judged whenever the CALLER named one (--message / --message-file, which is how
    the hook always calls in). A bare --staged with no message argument is the index-only mode:
    the COMMIT_EDITMSG lying in the git dir then belongs to some earlier commit, and judging it
    would report a defect about a message nobody is committing.
    """
    paths = [p for p in git("diff", "--cached", "--name-only").splitlines() if p]
    message_given = bool(MESSAGE_OVERRIDE)
    message = read_commit_message() if message_given else ""
    issues: list[Issue] = []
    if message_given:
        issues += gate_issues(check_message(message), check_capability_verification(paths, message),
                              check_gl_verification(paths, message))
    issues += gate_issues(check_docs_repeat(paths, parent_commit_paths(), message))
    issues += gate_issues(check_absolute_message(message))
    issues += gate_issues(lint_docs(paths))
    issues += check_staged_sources(paths, message)
    blocking, warnings = split_issues(issues)
    print_warnings(warnings)
    if blocking:
        subject = message.strip().splitlines()[0] if message.strip() else ""
        report(blocking, paths, subject)
        return 1
    return 0


def run_worktree() -> int:
    issues = check_worktree_sources()
    blocking, warnings = split_issues(issues)
    print_warnings(warnings)
    if not blocking:
        return 0
    print("commit gate: the working tree adds lines these rules refuse "
          "(the commit hook judges the same RULES):\n", file=sys.stderr)
    for rule, problem in blocking:
        prefix = f"[{rule}] " if rule else ""
        print(f"  - {prefix}{problem}", file=sys.stderr)
    print("\n  This is the same verdict the pre-commit hook will produce. Fix the lines,\n"
          "  or use the rule's in-place waiver when the exception is genuine.\n", file=sys.stderr)
    return 1


def run_range(span: str) -> int:
    failures = 0
    subjects: list[str] = []
    for line in git("log", "--format=%H%x00%s", span).splitlines():
        if "\x00" not in line:
            continue
        sha, subject = line.split("\x00", 1)
        subjects.append(subject)
        paths = [p for p in git("show", "--name-only", "--format=", sha).splitlines() if p]
        message = git("log", "-1", "--format=%B", sha)
        issues = (gate_issues(check_message(subject), check_capability_verification(paths, message),
                              check_gl_verification(paths, message))
                  + check_commit_sources(sha, message))
        blocking, warnings = split_issues(issues)
        print_warnings(warnings)
        if blocking:
            failures += 1
            print(f"commit gate: {sha[:9]} {subject}", file=sys.stderr)
            for rule, problem in blocking:
                prefix = f"[{rule}] " if rule else ""
                print(f"  - {prefix}{problem}", file=sys.stderr)
    corrections = sum(1 for subject in subjects if CORRECTION_SUBJECT.search(subject))
    if corrections:
        print(f"note: {corrections} correction-shaped commit(s) in {span}; review their diffs for a\n"
              "      lint candidate (protocol: .agents/skills/code-review/SKILL.md;\n"
              f"      known shapes: python -m ya_tools.checks.ya_lint_candidates {span})\n",
              file=sys.stderr)
    if failures:
        print(f"\ncommit gate: {failures} commit(s) in {span} violate the commit rules.\n"
              "  Review the findings and history ownership before choosing a correction.\n",
              file=sys.stderr)
        return 1
    return 0


def run_self_test() -> int:
    """Exercise every rule in both directions, and prove the warn valve cannot deadlock."""
    gpu = ["Engine/Source/Framework/RHI/Core/TextureUploadService.cpp"]
    gl = ["Engine/Source/Framework/RHI/Backend/OpenGL/GLPipeline.cpp"]
    gl_run = "Verified: gl=./ya b ya-runtime (GL-only tree) exit=0"
    docs = [".agents/skills/ya-build/SKILL.md"]
    real = ("Verified: vulkan=uv run --python 3.12 python "
            "Engine/Test/Integration/capability_gate.py --backend vulkan --strict exit=0")
    absolute_cases = [
        ("a message that names a host path is refused",
         "Verified: vulkan=cd /Users/norm/ya && ./ya b exit=0", True),
        ("a windows host path is refused",
         "Verified: vulkan=cd C:/Users/norm/ya && ./ya b exit=0", True),
        ("the workspace-root placeholder passes",
         "Verified: vulkan=cd ${workspace_root} && ./ya b exit=0 (darwin/arm64)", False),
        ("a stated reason waives the message rule",
         "Verified: vulkan=cd /Users/norm/ya && ./ya b exit=0\n\nGit: allow-absolute-path the report quotes a user path", False),
    ]
    docs_repeat_cases = [
        ("a second docs commit on the same file is refused", ["a.md"], ["a.md"], "[docs] x", True),
        ("a docs commit over an unrelated docs commit passes", ["a.md"], ["b.md"], "[docs] x", False),
        ("docs after code is an independent goal", ["a.md"], ["src.cpp"], "[docs] x", False),
        ("code after docs is an independent goal", ["a.cpp"], ["a.md"], "[rhi] x", False),
        ("a stated reason waives the repeat", ["a.md"], ["a.md"],
         "[docs] x\n\nGit: allow-docs-repeat two authors landed the same note", False),
    ]
    cases = [
        ("GPU path without a verification line is rejected", gpu, "[rhi] x\n", True),
        ("GPU path with a Vulkan attestation passes", gpu, "[rhi] x\n\n" + real + "\n", False),
        ("a bare claim (Verified: tested) is rejected", gpu, "[rhi] x\n\nVerified: tested\n", True),
        ("GL-only path with only a Vulkan attestation is rejected", gl, "[gl] x\n\n" + real + "\n", True),
        ("GL-only path with its own GL attestation passes", gl, "[gl] x\n\n" + gl_run + "\n", False),
        ("GL-only path cannot be exempted", gl, "[gl] x\n\nVerified: exempt comment reflow\n", True),
        ("a mixed commit still needs both attestations", gl + gpu,
         "[rhi] x\n\n" + real + "\n", True),
        ("explicit exemption passes", gpu, "[rhi] x\n\nVerified: exempt comments only\n", False),
        ("a docs-only commit is not asked", docs, "[docs] x\n", False),
    ]
    failures = 0
    total = 0
    for name, message, expect_problem in absolute_cases:
        total += 1
        problems = check_absolute_message(message)
        ok = bool(problems) == expect_problem
        print(f"self-test {'PASS' if ok else 'FAIL'}: {name}")
        if not ok:
            failures += 1
            for problem in problems:
                print(f"    {problem}")
    for name, staged, previous, message, expect_problem in docs_repeat_cases:
        total += 1
        problems = check_docs_repeat(staged, previous, message)
        ok = bool(problems) == expect_problem
        print(f"self-test {'PASS' if ok else 'FAIL'}: {name}")
        if not ok:
            failures += 1
            for problem in problems:
                print(f"    {problem}")
    for name, paths, message, expect_problem in cases:
        total += 1
        problems = check_capability_verification(paths, message) + check_gl_verification(paths, message)
        ok = bool(problems) == expect_problem
        print(f"self-test {'PASS' if ok else 'FAIL'}: {name}")
        if not ok:
            failures += 1
            for problem in problems:
                print(f"    {problem}")

    # The source rules are judged on added lines only, so the fixture is a diff, not a tree.
    # Every case names the direction it proves: a waiver must NOT make a bad line pass, and
    # a comment that merely mentions a typedef must NOT make a good commit red.
    source_cases = [
        ("absolute-paths", "a host home path is rejected",
         "Engine/Source/Framework/Core/Example.cpp", ["const char* p = \"/Users/norm/ya/build\";"], True),
        ("absolute-paths", "a windows host path is rejected",
         "Engine/Source/Framework/Core/Example.cpp", ["const char* p = \"C:/Users/norm/ya/build\";"], True),
        ("absolute-paths", "the workspace-root placeholder passes",
         "Engine/Source/Framework/Core/Example.cpp", ["const char* p = \"${workspace_root}/build\";"], False),
        ("absolute-paths", "a line that must name a host may waive with a reason",
         "Engine/Source/Framework/Core/Example.cpp",
         ["const char* p = \"/Users/norm/ya\";  // ya-lint: allow-absolute-path the report quotes a user path"], False),
        ("vfs-bypass", "a raw read stream is rejected",
         "Engine/Source/Framework/Core/Example.cpp", ["std::ifstream in(path);"], True),
        ("vfs-bypass", "the VFS read path passes",
         "Engine/Source/Framework/Core/Example.cpp", ["auto bytes = vfs().readFile(path);"], False),
        ("vfs-bypass", "a line with a stated reason passes",
         "Engine/Source/Framework/Core/Example.cpp",
         ["std::ifstream in(path);  // ya-lint: allow-vfs a driver hands us the descriptor"], False),
        ("fabricated-pointer", "a pointer built from an integer literal is rejected",
         "Engine/Test/Source/Render3D/SwitchTest.cpp",
         ["auto* buffer = reinterpret_cast<CommandBuffer*>(1);"], True),
        ("fabricated-pointer", "reinterpreting real storage passes",
         "Engine/Test/Source/Render3D/SwitchTest.cpp",
         ["auto* slot = reinterpret_cast<Slot*>(&_storage[tail]);"], False),
        ("typedef", "a new typedef is rejected",
         "Engine/Source/Framework/Core/Example.cpp", ["typedef int Handle;"], True),
        ("typedef", "a using alias passes",
         "Engine/Source/Framework/Core/Example.cpp", ["using Handle = int;"], False),
        ("typedef", "a C header mirror may waive with a reason",
         "Engine/Source/Framework/Core/Example.cpp",
         ["typedef struct VkInstance_T* VkInstance;  // ya-lint: allow-typedef C header mirror"], False),
        ("typedef", "a waiver without a reason is rejected",
         "Engine/Source/Framework/Core/Example.cpp", ["typedef int Handle;  // ya-lint: allow-typedef"], True),
        ("typedef", "a typedef inside a comment is prose",
         "Engine/Source/Framework/Core/Example.cpp", ["// we banned typedef here"], False),
        ("todo-owner", "a bare TODO is rejected",
         "Engine/Source/Framework/Core/Example.cpp", ["// TODO: fix later"], True),
        ("todo-owner", "an owned TODO passes",
         "Engine/Source/Framework/Core/Example.cpp", ["// TODO(#42): fix later"], False),
        ("todo-owner", "a ticket-style TODO passes",
         "Engine/Source/Framework/Core/Example.cpp", ["// TODO(PROJ-123): fix later"], False),
        ("todo-owner", "a TODO with only a word does not pass",
         "Engine/Source/Framework/Core/Example.cpp", ["// TODO(user): fix later"], True),
        ("manual-reflection", "a hand-listed registration in a .cpp is rejected",
         "Engine/Source/Framework/Core/Material.cpp",
         ["void ensure() { FPhongFamilyParams::__ensure_reflection_registered(); }"], True),
        ("manual-reflection", "the generic template wrapper in a header passes",
         "Engine/Source/Framework/Core/0_include/Core/Registration.h",
         ["template <class RefT> void ensure() { RefT::__ensure_reflection_registered(); }"], False),
        ("ui-attach", "per-node attach in an editor section is rejected",
         "Engine/Source/Applications/GameEditor/UI/Sections/EditorMeshRendererSection.cpp",
         ["ui::attach(tree, *row, child);"], True),
        ("ui-attach", "the host boundary attach passes",
         "Engine/Source/Applications/GameEditor/UI/Shell/EditorSurface.cpp",
         ["(void)ui::attach(*_tree, root.release(), slot);"], False),
    ]
    covered: dict[str, set[bool]] = {}
    for rule_id, name, path, added, expect_problem in source_cases:
        total += 1
        covered.setdefault(rule_id, set()).add(expect_problem)
        diff = "@@ -0,0 +1," + str(len(added)) + " @@" + chr(10) + "".join("+" + line + chr(10) for line in added)
        problems = scan_source_lines(path, added_lines(diff))
        ok = bool(problems) == expect_problem
        print(f"self-test {'PASS' if ok else 'FAIL'}: {name}")
        if not ok:
            failures += 1
            for rule, problem in problems:
                print(f"    [{rule}] {problem}")

    # The code-index rule reads the checkout's index; patch the reader so both directions run
    # without touching the tree. The unit test covers the real git/staged path end to end.
    header = "Engine/Source/Framework/Core/0_include/Core/Probe.h"
    original_reader = code_index_text
    try:
        globals()["code_index_text"] = lambda: ""
        total += 1
        bad = new_public_header_problems([header], "[core] x")
        covered.setdefault("code-index", set()).add(True)
        ok = len(bad) == 1 and bad[0][0] == "code-index"
        print(f"self-test {'PASS' if ok else 'FAIL'}: an unregistered public header is rejected")
        if not ok:
            failures += 1
        globals()["code_index_text"] = lambda: "[Probe.h](../" + header + ")"
        total += 1
        good = new_public_header_problems([header], "[core] x")
        covered.setdefault("code-index", set()).add(False)
        ok = good == []
        print(f"self-test {'PASS' if ok else 'FAIL'}: a registered public header passes")
        if not ok:
            failures += 1
    finally:
        globals()["code_index_text"] = original_reader

    # Meta-rule: a rule that has no known-bad case is a claim, and one with no known-good
    # case is a trap. Every registered rule must have both, plus a non-empty waiver.
    for rule in RULES.values():
        total += 1
        directions = covered.get(rule.id, set())
        ok = directions == {True, False} and bool(rule.waiver.strip()) and bool(rule.why.strip()) \
            and rule.status in ("block", "warn")
        print(f"self-test {'PASS' if ok else 'FAIL'}: rule {rule.id} has both directions, a waiver and a why")
        if not ok:
            failures += 1

    # Deadlock valve: the same finding must pass when its rule is demoted to warn. This is
    # what makes a wrong rule fixable by a commit instead of trapping work behind --no-verify.
    total += 1
    original = RULES["typedef"]
    RULES["typedef"] = dataclasses.replace(original, status="warn")
    try:
        blocking, warnings = split_issues([("typedef", "bad")])
        ok = not blocking and len(warnings) == 1
    finally:
        RULES["typedef"] = original
    print(f"self-test {'PASS' if ok else 'FAIL'}: a warn rule reports without blocking")
    if not ok:
        failures += 1

    print(f"self-test: {total - failures}/{total} as expected")
    return 1 if failures else 0

def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description="Commit gate (see the module docstring).")
    parser.add_argument("--staged", action="store_true", help="judge the staged index (pre-commit hook)")
    parser.add_argument("--worktree", action="store_true",
                        help="judge everything `git add -A` would stage (./ya lint --only commit-gate)")
    parser.add_argument("--range", help="audit a commit range, e.g. base..HEAD")
    parser.add_argument("--message", help="the message to judge, instead of the worktree COMMIT_EDITMSG")
    parser.add_argument("--message-file", help="a file to read the message from")
    parser.add_argument("--verbose", action="store_true",
                        help="print the git commands this gate runs; the hooks run it quiet")
    parser.add_argument("--self-test", action="store_true",
                        help="exercise every rule's pass and fail paths, plus the warn valve, then exit")
    parser.add_argument("--list-rules", action="store_true",
                        help="print every rule with its status, incident and waiver")
    parser.add_argument("--rule-stats", metavar="RANGE", nargs="?", const="main..HEAD",
                        help="count hits and waivers per rule (default main..HEAD): the "
                             "promotion/retirement signal")
    parser.add_argument("--repo", type=Path,
                        help="judge ANOTHER checkout instead of this one (a test points it at a throwaway repo)")
    args = parser.parse_args(argv)
    # A hook runs while someone is committing: the git commands it runs are not the reader's
    # business unless it fails. --verbose is for debugging the gate itself.
    launch.set_announce(args.verbose)
    if args.self_test:
        return run_self_test()
    if args.list_rules:
        return list_rules()
    if args.repo is not None:
        # The only honest fixture for a rule about git is a real git repo. Every rule below reads
        # through ROOT, so pointing ROOT at a throwaway checkout exercises the same code path.
        global ROOT
        ROOT = args.repo.resolve()
    if args.rule_stats is not None:
        return rule_stats(args.rule_stats)
    if args.message_file:
        MESSAGE_OVERRIDE.append(Path(args.message_file).read_text(encoding="utf-8", errors="replace"))
    elif args.message is not None:
        MESSAGE_OVERRIDE.append(args.message)
    # The executable bit is a property of what a clone receives, not of one commit, so it
    # is judged before the mode-specific rules and in both modes: --staged sees the index
    # about to be committed (honours GIT_INDEX_FILE), --range sees the index this branch
    # would land.
    exec_problems = check_entry_points()
    if exec_problems:
        print("commit gate: tracked entry points must be executable in the index:", file=sys.stderr)
        for problem in exec_problems:
            print(f"  - {problem}", file=sys.stderr)
        print("\n  Those paths are documented as direct commands; a 100644 entry hands every\n"
              "  clone a file git will not run (Permission denied), and the defect stays\n"
              "  invisible on a machine whose worktree copy happens to be 755.\n", file=sys.stderr)
        return 1
    if args.range:
        return run_range(args.range)
    if args.worktree:
        return run_worktree()
    return run_staged()


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
