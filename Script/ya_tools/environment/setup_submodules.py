"""Materialize this checkout's submodules with git, not with links.

The repository has four submodules (Engine/Plugins/{log.cc,utility.cc},
Engine/ThirdParty/{LearnOpenGL,Vulkan-Samples-Assets}). Their objects live once, in the primary
checkout's .git/modules/<path>; a lane gets a LINKED WORKTREE of the commit its index records
(git worktree add --detach), and git itself wrote that pointer. So git submodule status,
git submodule update, rebase and switch all work inside a lane, and the index gitlink is the
single authority for which content a lane has.

What this replaced, and why it cannot come back: the first layout made a lane's heavy submodule a
SYMLINK into the primary checkout. That is a second truth -- the lane sees whatever the primary
happens to have -- and it makes git refuse the path outright (expected submodule path not to be a
symbolic link), so git submodule status exits 128 in exactly the checkout the user is about to
work in.

Materialization itself lives in Script/agent/ya_worktree.py, because the lane bootstrap and
repair need the same implementation; this script is the entry point ./ya setup uses, and it
imports that one lazily (ya_worktree imports this module).

Usage
-----
    uv run --python 3.12 python -m ya_tools.environment.setup_submodules   # this checkout, idempotent
    ... --checkout <path>                                             # throwaway checkout (tests)
"""
from __future__ import annotations

import argparse
import os
import subprocess
import sys
from pathlib import Path

from ya_tools.environment.submodule_config import normalize_all as normalize_core_worktrees
from ya_tools.paths import REPO_ROOT, SCRIPT_DIR
from ya_tools import launch  # the one place this tooling records a child process


_GIT_ENV = dict(os.environ, GIT_TERMINAL_PROMPT="0")


def _git(*args: str, cwd: Path | None = None, check: bool = True) -> subprocess.CompletedProcess[str]:
    try:
        return launch.probe(["git", *args], cwd=cwd, check=check, text=True, capture_output=True, env=_GIT_ENV)
    except FileNotFoundError:
        raise RuntimeError("git is not available on PATH") from None


def is_git_repo(path: Path) -> bool:
    """True only when path is itself a checkout (has its own .git).

    git rev-parse must not be used here: it walks up and would report the parent repo for an empty
    submodule placeholder directory.
    """
    try:
        return (path / ".git").exists()
    except OSError:
        return False


def all_submodule_paths(checkout: Path) -> list[str]:
    """Every submodule path this checkout declares, read from its own .gitmodules."""
    result = _git("config", "-f", str(checkout / ".gitmodules"), "--get-regexp",
                  "^submodule[.].*[.]path$", check=False)
    if result.returncode != 0:
        return []
    return [line.partition(" ")[2].strip() for line in result.stdout.splitlines()]


def _checkout_primary(checkout: Path) -> Path:
    """The checkout that owns .git/modules (the primary), asked of git so a test can use a copy."""
    result = _git("rev-parse", "--path-format=absolute", "--git-common-dir", cwd=checkout, check=False)
    if result.returncode == 0 and result.stdout.strip():
        return Path(result.stdout.strip()).parent
    return checkout


def _keep_core_worktree_honest(paths: list[str], where: str, primary: Path) -> None:
    """Normalize the submodules' shared core.worktree; the rules live in ya_submodule_config.

    Why this is needed at all: git submodule update --init run inside a linked worktree clears
    core.worktree in the shared config (<primary>/.git/modules/<rel>/config). A checkout still
    resolves without it, so nothing looks wrong -- until the next worktree add in that submodule
    lets git stamp the value from the worktree admin dir (three levels too deep, pointing at that
    lane), after which every git command in the primary checkout is fatal. Nothing here writes a
    worktree path itself: the one arithmetic is value_for().
    """
    for note in normalize_core_worktrees(primary, paths):
        print(f"   {where}: {note}")


def missing_tracked_files(path: Path) -> bool:
    """True when tracked files are missing from the working tree (interrupted checkout)."""
    result = _git("diff", "HEAD", "--name-only", "--diff-filter=D", cwd=path, check=False)
    return bool(result.stdout.strip())


def ensure_small_submodules(small: list[str], checkout: Path | None = None) -> None:
    """Check out the given submodules and keep their shared core.worktree honest.

    Kept as its own entry because the lane bootstrap calls it for one path at a time. Normalized on
    BOTH sides of the update: before, because a value left broken by an earlier run makes the update
    itself fail with "cannot chdir"; after, because the update is what clears it.
    """
    if not small:
        return
    target = Path(checkout) if checkout is not None else REPO_ROOT
    primary = _checkout_primary(target)
    _keep_core_worktree_honest(small, "before submodule update", primary)
    result = _git("submodule", "update", "--init", "--", *small, cwd=target, check=False)
    if result.returncode != 0:
        print("   warn: git submodule update --init for " + ", ".join(small) + " failed:")
        print("   " + result.stderr.strip())
    _keep_core_worktree_honest(small, "after submodule update", primary)
    for path in small:
        sub = target / path
        if not is_git_repo(sub):
            continue
        # Self-heal interrupted checkouts: git submodule update skips repos whose HEAD already
        # matches, even if a killed agent left the working tree empty. Restoring tracked files is
        # safe (third-party content only); modified files are untouched.
        if missing_tracked_files(sub):
            print(f"-- Restoring missing files in {path} (interrupted checkout?)")
            _git("checkout", "-f", "HEAD", cwd=sub, check=False)


def _materializer():
    """ya_worktree owns submodule materialization; imported here because it imports this module."""
    agent_dir = SCRIPT_DIR / "agent"
    if str(agent_dir) not in sys.path:
        sys.path.insert(0, str(agent_dir))
    import ya_worktree  # noqa: PLC0415  (deliberate: breaks the import cycle)
    return ya_worktree


def setup_primary(checkout: Path) -> int:
    """In the primary checkout, standard git materializes the submodules.

    git owns the module store (.git/modules/<path>) and the checkout; there is nothing to link, and
    no path is special-cased by size any more.
    """
    paths = all_submodule_paths(checkout)
    if not paths:
        return 0
    primary = _checkout_primary(checkout)
    _keep_core_worktree_honest(paths, "before submodule update", primary)
    result = _git("submodule", "update", "--init", "--", *paths, cwd=checkout, check=False)
    _keep_core_worktree_honest(paths, "after submodule update", primary)
    if result.returncode != 0:
        print("   warn: git submodule update --init failed (submodules with local changes are left")
        print("   untouched):")
        print("   " + result.stderr.strip())
        return 1
    return 0


def setup_linked_worktree(checkout: Path) -> int:
    """In a lane, every submodule becomes a linked worktree of its indexed commit.

    The same call the lane bootstrap and repair make -- one implementation, so a lane cannot end up
    with content that follows the primary instead of the pin it recorded.
    """
    worktree = _materializer()
    if worktree.materialize_submodules(checkout):
        return 0
    primary = _checkout_primary(checkout)
    print(f"   warn: submodule worktrees are incomplete in {checkout}", file=sys.stderr)
    print(f"   warn: the module store lives in {primary}. If a submodule repo is missing there,",
          file=sys.stderr)
    print("   run git submodule update --init in that checkout first, or repair this lane with:",
          file=sys.stderr)
    print(f"     uv run --python 3.12 python Script/agent/ya_worktree.py repair --path {checkout}",
          file=sys.stderr)
    return 1


def setup(checkout: Path | None = None) -> int:
    """Materialize this checkout's submodules the way git models them. Idempotent."""
    checkout = Path(checkout) if checkout is not None else REPO_ROOT
    if not is_git_repo(checkout):
        print("-- Not a git checkout; skipping submodule setup")
        return 0
    primary = _checkout_primary(checkout)
    if primary.resolve() == checkout.resolve():
        return setup_primary(checkout)
    return setup_linked_worktree(checkout)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--checkout", type=Path, default=REPO_ROOT,
                        help="Checkout to materialize (default: this script's repository).")
    return setup(parser.parse_args().checkout)


if __name__ == "__main__":
    sys.exit(main())
