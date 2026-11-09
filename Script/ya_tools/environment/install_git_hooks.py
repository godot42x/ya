#!/usr/bin/env python3
"""Point this clone at the tracked hooks directory, once.

Why not write the hook into .git/hooks: that directory is not part of the working tree, so a
hook living there is not versioned, and every clone gets a different (usually absent) copy.
The hook body is tracked in .githooks/, and this script sets core.hooksPath so git runs it.

What still cannot be versioned is the configuration itself: core.hooksPath is per clone. So
the install runs from two places -- here on demand, and from the build-free gate phase of
`ya ci` on every run -- and on the landing path `ya ci` also audits main..HEAD, which catches
the commits of a clone that never ran either.

Usage:
    uv run --python 3.12 python -m ya_tools.environment.install_git_hooks            # set core.hooksPath
    uv run --python 3.12 python -m ya_tools.environment.install_git_hooks --check    # report without writing
    uv run --python 3.12 python -m ya_tools.environment.install_git_hooks --uninstall
"""

from __future__ import annotations

import argparse
import os
import subprocess
import sys
from pathlib import Path

# The gate owns the rule for every tracked entry point (Script/agent/*.sh, .githooks/*),
# not only for the hook: this script runs from the build-free gate phase of `ya ci` on
# every branch -- including main -- so it is also where a wrong mode on an already
# landed script gets caught.
from ya_tools.checks.ya_agent_commit_gate import check_entry_points
from ya_tools import launch  # the one place this tooling records a child process

HOOKS_DIR = ".githooks"


def git(*args: str) -> subprocess.CompletedProcess:
    return launch.probe(["git", *args], capture_output=True, text=True, check=False)


def current_hooks_path() -> str:
    return git("config", "--get", "core.hooksPath").stdout.strip()


def index_mode(path: str) -> str:
    out = git("ls-files", "-s", path).stdout.strip()
    return out.split()[0] if out else ""

def agent_script_mode_problems() -> list[str]:
    """Script/agent/*.sh are invoked directly, so the index must carry 100755 for each.

    Same failure class as the hook body below, and it hides the same way: with core.filemode=false
    -- which is the setting on this checkout -- git never reports a disk/index difference, so a 755
    file committed as 644 looks correct locally and arrives in every clone as a file the shell
    refuses to run. ya_build.py shipped that way and the documented build command failed on its
    first line before xmake was ever reached.
    """
    problems: list[str] = []
    for line in git("ls-files", "-s", "Script/agent").stdout.splitlines():
        meta, _, path = line.partition("\t")
        fields = meta.split()
        if not fields or not path.endswith(".sh"):
            continue
        mode = fields[0]
        if mode != "100755":
            problems.append(f"{path} is {mode} in the index, so a clone gets a script the shell cannot "
                            f"run (fix: git update-index --chmod=+x {path})")
    return problems


def repo_root() -> Path:
    out = git("rev-parse", "--show-toplevel").stdout.strip()
    return Path(out) if out else Path.cwd()


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description="Point this clone at .githooks/.")
    parser.add_argument("--check", action="store_true", help="report the current state, write nothing")
    parser.add_argument("--uninstall", action="store_true", help="unset core.hooksPath")
    args = parser.parse_args(argv)

    configured = current_hooks_path()
    ours = configured == HOOKS_DIR

    if args.check:
        problems: list[str] = list(agent_script_mode_problems())
        if not ours:
            problems.append(f"core.hooksPath is {configured or 'unset'}, not {HOOKS_DIR}")
        root = repo_root()
        hook = root / HOOKS_DIR / "commit-msg"
        if not hook.exists():
            problems.append(f"{HOOKS_DIR}/commit-msg is missing")
        else:
            if not hook.stat().st_mode & 0o111:
                problems.append(f"{HOOKS_DIR}/commit-msg is not executable on disk")
            mode = index_mode(f"{HOOKS_DIR}/commit-msg")
            if mode and mode != "100755":
                problems.append(f"{HOOKS_DIR}/commit-msg is {mode} in the index, so a clone gets a hook "
                                "git cannot run (fix: git update-index --chmod=+x)")
        hook_problems = list(problems)
        problems.extend(check_entry_points())
        if problems:
            for problem in problems:
                print(f"commit gate: {problem}", file=sys.stderr)
            if hook_problems:
                print("commit gate: run uv run --python 3.12 python -m ya_tools.environment.install_git_hooks", file=sys.stderr)
            return 1
        print(f"commit gate: installed (core.hooksPath={configured}, body tracked and executable)")
        return 0

    if args.uninstall:
        if ours:
            git("config", "--unset", "core.hooksPath")
            print("commit gate: core.hooksPath unset")
        else:
            print(f"commit gate: nothing of ours to unset (core.hooksPath={configured or 'unset'})")
        return 0

    if configured and not ours:
        print(f"commit gate: core.hooksPath is already {configured}; not overwriting it.\n"
              "  Call .githooks/commit-msg from there, or unset it first.", file=sys.stderr)
        return 1

    root = repo_root()
    hook = root / HOOKS_DIR / "commit-msg"
    if not hook.exists():
        print(f"commit gate: {hook} is missing; the repository is incomplete", file=sys.stderr)
        return 1
    hook.chmod(hook.stat().st_mode | 0o755)

    # git runs the hook directly, so the executable bit has to be in the *index* as well: a clone
    # that gets 100644 back has a gate that git silently skips. The ci gate calls this script, so
    # a wrong mode fails there instead of being discovered after a docs-only commit lands.
    mode = index_mode(str(hook.relative_to(root)))
    if mode and mode != "100755":
        print(f"commit gate: {hook.relative_to(root)} is {mode} in the index; a clone would get a hook "
              f"git cannot run.\n  Fix with: git update-index --chmod=+x .githooks/commit-msg",
              file=sys.stderr)
        return 1

    # Same rule for the other documented entry points: `Script/agent/ya_build.py` is called
    # directly from the docs, so a clone that receives it as 100644 cannot build at all.
    entry_problems = check_entry_points()
    if entry_problems:
        for problem in entry_problems:
            print(f"commit gate: {problem}", file=sys.stderr)
        return 1

    if ours:
        print(f"commit gate: core.hooksPath={HOOKS_DIR} already set; hook is executable")
        return 0
    git("config", "core.hooksPath", HOOKS_DIR)
    print(f"commit gate: core.hooksPath={HOOKS_DIR} (hook body is tracked, so pulls update it)")
    print("  it refuses a .agent/-only commit unless the message carries a Docs-only: reason")
    print("  and YA_COMMIT_ALLOW_DOCS_ONLY=1 is set for that call; see AGENTS.md Git section")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
