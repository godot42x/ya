"""Materialize this checkout's submodules with git: one module store per checkout.

The repository has four submodules (Engine/Plugins/{log.cc,utility.cc},
Engine/ThirdParty/{LearnOpenGL,Vulkan-Samples-Assets}). The primary checkout keeps git's normal
layout (<primary>/.git/modules/<path>). A lane gets its OWN module store, cloned from the primary
checkout's copy of each submodule: `git -c submodule.<path>.url=<primary>/<path> submodule update
--init` needs no network and shares no state. Nothing a lane does can break the primary's git, and
`git worktree remove --force` leaves nothing behind to prune.

What this replaced, and why it cannot come back: lanes used to get a LINKED WORKTREE of the shared
module store, so every checkout shared one `core.worktree` value. Git rewrites that value from
whichever checkout runs an update, so the primary can end up with a pointer into a lane and every
git command in it dies with "cannot chdir". The first layout was worse: a SYMLINK into the primary
checkout, which git refuses outright ("expected submodule path not to be a symbolic link", exit 128
in exactly the lane the user is about to work in).

Materialization for a lane lives in Script/agent/ya_worktree.py, because the lane bootstrap and
repair share it; this module owns the one `git submodule update` implementation and the ./ya setup
entry point (ya_worktree imports this module, so the import there is one-way).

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


def missing_tracked_files(path: Path) -> bool:
    """True when tracked files are missing from the working tree (interrupted checkout)."""
    result = _git("diff", "HEAD", "--name-only", "--diff-filter=D", cwd=path, check=False)
    return bool(result.stdout.strip())


def update_submodules(paths: list[str], checkout: Path, *,
                      reference_root: Path | None = None) -> subprocess.CompletedProcess[str]:
    """One `git submodule update --init` for these paths.

    reference_root is how a lane gets its own module store without touching the network: each
    submodule's URL is overridden for this command only, to the primary checkout's copy of it.
    Nothing is written to the repository's config, so the primary's remotes stay untouched.
    """
    args: list[str] = []
    if reference_root is not None:
        for rel in paths:
            args += ["-c", f"submodule.{rel}.url={reference_root / rel}"]
    args += ["submodule", "update", "--init", "--", *paths]
    return _git(*args, cwd=checkout, check=False)


def ensure_submodules(paths: list[str], checkout: Path | None = None, *,
                      reference_root: Path | None = None) -> bool:
    """Bring these submodules to their pinned commits, then self-heal interrupted checkouts.

    Returns True when the update succeeded. Modified files inside a submodule keep git from moving
    it (that is git's own safety), so failure is reported, not retried.
    """
    if not paths:
        return True
    target = Path(checkout) if checkout is not None else REPO_ROOT
    result = update_submodules(paths, target, reference_root=reference_root)
    if result.returncode != 0:
        print("   warn: git submodule update --init for " + ", ".join(paths) + " failed:")
        print("   " + result.stderr.strip())
        return False
    for path in paths:
        sub = target / path
        if not is_git_repo(sub):
            continue
        # git submodule update skips repos whose HEAD already matches, even if a killed agent left
        # the working tree empty. Restoring tracked files is safe (third-party content only), and
        # modified files are untouched.
        if missing_tracked_files(sub):
            print(f"-- Restoring missing files in {path} (interrupted checkout?)")
            _git("checkout", "-f", "HEAD", cwd=sub, check=False)
    return True


def _materializer():
    """ya_worktree owns a lane's materialization; imported here because it imports this module."""
    agent_dir = SCRIPT_DIR / "agent"
    if str(agent_dir) not in sys.path:
        sys.path.insert(0, str(agent_dir))
    import ya_worktree  # noqa: PLC0415  (deliberate: breaks the import cycle)
    return ya_worktree


def setup_primary(checkout: Path) -> int:
    """In the primary checkout, standard git materializes the submodules.

    git owns the module store (.git/modules/<path>) and the checkout; there is nothing to link and
    no path is special-cased by size.
    """
    paths = all_submodule_paths(checkout)
    if not paths:
        return 0
    return 0 if ensure_submodules(paths, checkout) else 1


def setup_linked_worktree(checkout: Path) -> int:
    """In a lane, every submodule gets its own store from the primary checkout's copy.

    The same call the lane bootstrap and repair make, so a lane cannot end up with content that
    follows the primary instead of the pin it recorded.
    """
    worktree = _materializer()
    if worktree.materialize_submodules(checkout):
        return 0
    primary = _checkout_primary(checkout)
    print(f"   warn: submodule checkouts are incomplete in {checkout}", file=sys.stderr)
    print(f"   warn: each lane clones from {primary}; if a submodule is missing there,",
          file=sys.stderr)
    print("   run ./ya setup in that checkout first, or repair this lane with:", file=sys.stderr)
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
