#!/usr/bin/env python3
"""Commit gate: refuse the commits that make history lie about what was done.

The rule this enforces is the one in .agent/plan/AGENTS.md -- a checkpoint commit
carries its code, its verification and its progress note together, so a commit whose
whole diff is .agent/ is a fragment of some other commit. That is how a line ends up
with five "progress" commits describing one afternoon.

Two entry points, one rule set:

  --staged       the git pre-commit hook: judges the index about to be committed
                 (honours GIT_INDEX_FILE, so the shared-workspace temporary-index
                 recipe is judged the same way).
  --range A..B   the audit run by "ya ci": judges commits already made, so
                 --no-verify and machines without the hook are caught too.

Rules:
  1. No docs-only commits. .agent/-only diffs are rejected unless the message carries
     a "Docs-only: <reason>" trailer AND YA_COMMIT_ALLOW_DOCS_ONLY=1 is set for that
     call. Both are needed: the env var is the deliberate act, the trailer is what a
     reader sees a year later.
  2. Subject format: [module] message, at most 72 columns.
  3. Staged .agent/ docs get linted (ya_agent_docs_lint.py), so a broken index fails
     before the commit instead of after.
  4. Tracked entry points (the executable scripts under Script/agent/, everything in
     .githooks/) must be 100755 in the index. They are documented as direct commands,
     so a clone that gets 100644 has a command that dies with Permission denied before
     it does anything -- the same defect the hook-mode check guards, generalized.
"""

from __future__ import annotations

import argparse
import os
import re
import subprocess
import sys
from pathlib import Path

from ya_tools.paths import REPO_ROOT  # the one path authority
from ya_tools import launch  # the one place this tooling records a child process

ROOT = REPO_ROOT
SUBJECT = re.compile(r"^\[[a-z0-9][a-z0-9/_.+-]*\] \S")
MAX_SUBJECT = 100
DOCS_PREFIXES = (".agent/",)
DOCS_SUFFIXES = (".md",)
ALLOW_ENV = "YA_COMMIT_ALLOW_DOCS_ONLY"
TRAILER = re.compile(r"^Docs-only:\s*\S", re.IGNORECASE | re.MULTILINE)

# A commit that touches the GPU resource seam has to say, in machine-checkable form, that a REAL program
# started on both backends. Unit tests are not that proof: the batch that motivated this rule had a green
# build, ya-render-2d-test 34/34 green, and an editor that exited 133 on Vulkan.
CAPABILITY_PREFIXES = (
    "Engine/Shader/",
    "Engine/Source/Framework/RHI/",
    "Engine/Source/Framework/Render/Render2D/",
)
EXEMPT_LINE = re.compile(r"^Verified:\s*exempt\s+\S", re.IGNORECASE | re.MULTILINE)
# Both halves must name a real entry point, so `Verified: tested` cannot satisfy it: the command text is
# what a reader re-runs, and a bare claim is exactly the thing that failed us.
VERIFIED_LINE = re.compile(
    r"^Verified:\s*vulkan=(?P<vulkan>.+?)\s+exit=0\s*;\s*gl=(?P<gl>.+?)\s+exit=0\s*$",
    re.IGNORECASE | re.MULTILINE,
)
MIN_COMMAND_CHARS = 20


def git(*args: str) -> str:
    out = launch.probe(["git", *args], cwd=ROOT, capture_output=True, text=True)
    if out.returncode != 0:
        raise SystemExit(f"commit gate: git {' '.join(args)} failed: {out.stderr.strip()}")
    return out.stdout


def is_docs_only(paths: list[str]) -> bool:
    if not paths:
        return False
    return all(p.startswith(DOCS_PREFIXES) or p.endswith(DOCS_SUFFIXES) for p in paths)


def report(problems: list[str], paths: list[str], subject: str) -> None:
    label = "docs-only" if is_docs_only(paths) else "commit"
    print(f"commit gate: refusing this {label} commit.\n", file=sys.stderr)
    for problem in problems:
        print(f"  - {problem}", file=sys.stderr)
    print(f"\n  subject: {subject or '(empty)'}", file=sys.stderr)
    print(f"  paths:   {len(paths)} file(s)", file=sys.stderr)
    for path in paths[:8]:
        print(f"           {path}", file=sys.stderr)
    if len(paths) > 8:
        print(f"           ... {len(paths) - 8} more", file=sys.stderr)
    print(
        "\n  A checkpoint commit carries its code, its verification and its progress note\n"
        "  together (.agent/plan/AGENTS.md). Fold the note into the change it records; only a\n"
        "  real correction of a false statement stands alone, and then it has to say so:\n\n"
        f"    YA_COMMIT_ALLOW_DOCS_ONLY=1 git commit ...   with a body line\n"
        "    Docs-only: <what is wrong today and why this cannot ride with a code change>\n",
        file=sys.stderr,
    )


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
        problems.append(f"subject is {len(subject)} columns; keep it under {MAX_SUBJECT}")
    return problems


def check_docs_only(paths: list[str], message: str, allow_env: bool) -> list[str]:
    if not is_docs_only(paths):
        return []
    if allow_env and TRAILER.search(message):
        return []
    why = ("declares no Docs-only: reason" if not TRAILER.search(message)
           else f"{ALLOW_ENV} is not set")
    return ["the whole diff is documentation, so it records work that landed in another "
            f"commit (and {why})"]


def touches_capability_surface(paths: list[str]) -> bool:
    return any(p.startswith(CAPABILITY_PREFIXES) for p in paths)


def check_capability_verification(paths: list[str], message: str) -> list[str]:
    """Reject a GPU-seam commit whose body does not prove a real program started."""
    if not touches_capability_surface(paths):
        return []
    if EXEMPT_LINE.search(message):
        return []
    match = VERIFIED_LINE.search(message)
    if match:
        short = [k for k in ("vulkan", "gl") if len(match.group(k).strip()) < MIN_COMMAND_CHARS]
        if short:
            return ["`Verified:` names no real entry point for " + ", ".join(short) +
                    " -- write the command, not a claim"]
        return []
    return [
        "this commit touches the GPU resource seam (Engine/Shader, RHI, Render/Render2D), so the body",
        "must carry a machine-checkable verification line:",
        "    Verified: vulkan=<command> exit=0; gl=<command> exit=0",
        "or declare an exemption: `Verified: exempt <reason>`.",
        "Green unit tests are not that proof: a commit in this repository had a green build and",
        "ya-render-2d-test 34/34 while the Vulkan editor exited 133.",
    ]

def lint_docs(paths: list[str]) -> list[str]:
    if not any(p.startswith(DOCS_PREFIXES) for p in paths):
        return []
    # -m, not a path: the lint is part of this installed package and imports ya_tools.paths, so a
    # bare file invocation would put its own directory on sys.path and fail before it scanned.
    out = launch.probe([sys.executable, "-m", "ya_tools.checks.ya_agent_docs_lint"],
                         cwd=ROOT, capture_output=True, text=True)
    if out.returncode == 0:
        return []
    detail = (out.stdout + out.stderr).strip().splitlines()
    return ["ya_agent_docs_lint.py failed: " + (detail[0] if detail else "see output")]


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
    problems = check_message(message) if message_given else []
    problems += check_docs_only(paths, message, os.environ.get(ALLOW_ENV) == "1")
    problems += check_capability_verification(paths, message)
    problems += lint_docs(paths)
    if problems:
        subject = message.strip().splitlines()[0] if message.strip() else ""
        report(problems, paths, subject)
        return 1
    return 0


def run_range(span: str) -> int:
    failures = 0
    for line in git("log", "--format=%H%x00%s", span).splitlines():
        if "\x00" not in line:
            continue
        sha, subject = line.split("\x00", 1)
        paths = [p for p in git("show", "--name-only", "--format=", sha).splitlines() if p]
        message = git("log", "-1", "--format=%B", sha)
        # An audit judges the trailer, not the env var: the trailer is the visible justification
        # a reader sees later, and a commit that carries one was a deliberate act at the time.
        problems = (check_message(subject) + check_docs_only(paths, message, allow_env=True)
                    + check_capability_verification(paths, message))
        if problems:
            failures += 1
            print(f"commit gate: {sha[:9]} {subject}", file=sys.stderr)
            for problem in problems:
                print(f"  - {problem}", file=sys.stderr)
    if failures:
        print(f"\ncommit gate: {failures} commit(s) in {span} violate the checkpoint rule.\n"
              "  Rewrite them (they are yours and unpushed) rather than adding a revert:\n"
              "  .agent/skills/history-rewrite/references/shared-workspace.md\n", file=sys.stderr)
        return 1
    return 0


def run_self_test() -> int:
    """Prove the capability rule can fail as well as pass -- an unexercised gate is decoration."""
    gpu = ["Engine/Source/Framework/RHI/Core/TextureUploadService.cpp"]
    docs = [".agent/skills/ya-build/SKILL.md"]
    real = ("Verified: vulkan=ya-runtime --ya-project=Example/HelloMaterial --exit-after-frame=30 exit=0; "
            "gl=ya-runtime --backend opengl --exit-after-frame=30 exit=0")
    cases = [
        ("GPU path without a verification line is rejected", gpu, "[rhi] x\n", True),
        ("GPU path with a real two-backend line passes", gpu, "[rhi] x\n\n" + real + "\n", False),
        ("a bare claim (Verified: tested) is rejected", gpu, "[rhi] x\n\nVerified: tested\n", True),
        ("explicit exemption passes", gpu, "[rhi] x\n\nVerified: exempt comments only\n", False),
        ("a docs-only commit is not asked", docs, "[docs] x\n", False),
    ]
    failures = 0
    for name, paths, message, expect_problem in cases:
        problems = check_capability_verification(paths, message)
        ok = bool(problems) == expect_problem
        print(f"self-test {'PASS' if ok else 'FAIL'}: {name}")
        if not ok:
            failures += 1
            for problem in problems:
                print(f"    {problem}")
    print(f"self-test: {len(cases) - failures}/{len(cases)} as expected")
    return 1 if failures else 0

def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description="Commit gate (see the module docstring).")
    parser.add_argument("--staged", action="store_true", help="judge the staged index (pre-commit hook)")
    parser.add_argument("--range", help="audit a commit range, e.g. base..HEAD")
    parser.add_argument("--message", help="the message to judge, instead of the worktree COMMIT_EDITMSG")
    parser.add_argument("--message-file", help="a file to read the message from")
    parser.add_argument("--self-test", action="store_true",
                        help="exercise the capability rule's pass and fail paths, then exit")
    parser.add_argument("--repo", type=Path,
                        help="judge ANOTHER checkout instead of this one (a test points it at a throwaway repo)")
    args = parser.parse_args(argv)
    if args.self_test:
        return run_self_test()
    if args.repo is not None:
        # The only honest fixture for a rule about git is a real git repo. Every rule below reads
        # through ROOT, so pointing ROOT at a throwaway checkout exercises the same code path.
        global ROOT
        ROOT = args.repo.resolve()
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
    return run_staged()


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
