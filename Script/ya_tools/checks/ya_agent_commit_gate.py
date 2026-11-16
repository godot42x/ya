#!/usr/bin/env python3
"""Structural commit checks: subject, verification attestation, docs and executable modes.

--staged checks index paths and, when supplied, the proposed message. Documentation
lint reads the current checkout; it does not prove staged prose or capability claims.
--range audits messages and paths in existing commits. Independent docs changes are
valid goals and require no override. A Verified line records a rerunnable command
or an explicit exemption; this gate does not execute that command or verify its truth.
"""

from __future__ import annotations

import argparse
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
GUIDANCE_PREFIXES = (".agent/", ".cursor/agents/")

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


def git(*args: str) -> str:
    out = launch.probe(["git", *args], cwd=ROOT, capture_output=True, text=True)
    if out.returncode != 0:
        raise SystemExit(f"commit gate: git {' '.join(args)} failed: {out.stderr.strip()}")
    return out.stdout


def report(problems: list[str], paths: list[str], subject: str) -> None:
    print("commit gate: refusing this commit.\n", file=sys.stderr)
    for problem in problems:
        print(f"  - {problem}", file=sys.stderr)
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


def check_capability_verification(paths: list[str], message: str) -> list[str]:
    """Check the shape of a Vulkan attestation; commands are not executed here."""
    if not touches_capability_surface(paths):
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
    if message_given:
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
        problems = check_message(subject) + check_capability_verification(paths, message)
        if problems:
            failures += 1
            print(f"commit gate: {sha[:9]} {subject}", file=sys.stderr)
            for problem in problems:
                print(f"  - {problem}", file=sys.stderr)
    if failures:
        print(f"\ncommit gate: {failures} commit(s) in {span} violate the commit rules.\n"
              "  Review the findings and history ownership before choosing a correction.\n",
              file=sys.stderr)
        return 1
    return 0


def run_self_test() -> int:
    """Exercise attestation syntax in both directions; no runtime is launched."""
    gpu = ["Engine/Source/Framework/RHI/Core/TextureUploadService.cpp"]
    docs = [".agent/skills/ya-build/SKILL.md"]
    real = ("Verified: vulkan=uv run --python 3.12 python "
            "Engine/Test/Integration/capability_gate.py --backend vulkan --strict exit=0")
    cases = [
        ("GPU path without a verification line is rejected", gpu, "[rhi] x\n", True),
        ("GPU path with a Vulkan attestation passes", gpu, "[rhi] x\n\n" + real + "\n", False),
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
