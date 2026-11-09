"""Configure submodules at this checkout's index gitlinks.

Linked worktrees share Git objects with the primary checkout, never its working
files. Configuration neither hides drift nor discards local modifications.
"""
from __future__ import annotations

import os
import subprocess
import sys
from pathlib import Path

from ya_shared_cache import is_dir_link, is_main_repo, main_repo_root

REPO_ROOT = Path(__file__).resolve().parent.parent
_GIT_ENV = dict(os.environ, GIT_TERMINAL_PROMPT="0")


def _git(*args: str, cwd: Path | None = None) -> str:
    result = subprocess.run(
        ["git", *args], cwd=cwd or REPO_ROOT, check=True, text=True,
        capture_output=True, env=_GIT_ENV,
    )
    return result.stdout.strip()


def index_gitlink_sha(path: str) -> str:
    for line in _git("ls-files", "-s", "--", path).splitlines():
        fields = line.split()
        if fields[:1] == ["160000"] and fields[2] == "0":
            return fields[1]
    raise RuntimeError(f"{path}: no stage-zero gitlink in this checkout")


def all_submodule_paths() -> list[str]:
    if not (REPO_ROOT / ".gitmodules").exists():
        return []
    values = _git("config", "-f", str(REPO_ROOT / ".gitmodules"),
                  "--get-regexp", r"^submodule\..*\.path$")
    return [line.partition(" ")[2].strip() for line in values.splitlines()]


def ensure_submodule_worktree(path: str, target: Path) -> None:
    checkout = REPO_ROOT / path
    sha = index_gitlink_sha(path)
    if is_dir_link(checkout):
        raise RuntimeError(f"{path}: directory link is unsupported; run ya_worktree.py repair")
    if (checkout / ".git").exists():
        head = _git("rev-parse", "HEAD", cwd=checkout)
        if head != sha:
            if _git("status", "--porcelain", cwd=checkout):
                raise RuntimeError(f"{path}: dirty checkout at {head}, expected {sha}")
            _git("checkout", "--detach", sha, cwd=checkout)
        if _git("diff", "HEAD", "--name-only", "--diff-filter=D", cwd=checkout):
            raise RuntimeError(f"{path}: missing tracked files; repair explicitly")
    else:
        if not (target / ".git").exists():
            raise RuntimeError(f"{path}: primary module repository is missing at {target}")
        if checkout.exists():
            if any(checkout.iterdir()):
                raise RuntimeError(f"{path}: nonempty directory is not a Git checkout")
            checkout.rmdir()
        _git("worktree", "add", "--detach", str(checkout), sha, cwd=target)
    _git("update-index", "--no-skip-worktree", "--", path)
    print(f"-- {path}: gitlink {sha[:12]}")


def main() -> int:
    if not (REPO_ROOT / ".git").exists():
        print("-- Not a git checkout; skipping submodule setup")
        return 0
    paths = all_submodule_paths()
    if is_main_repo():
        if paths:
            _git("submodule", "update", "--init", "--", *paths)
    else:
        primary = main_repo_root()
        for path in paths:
            ensure_submodule_worktree(path, primary / path)
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (RuntimeError, subprocess.CalledProcessError) as error:
        print(f"submodule setup failed: {error}", file=sys.stderr)
        if isinstance(error, subprocess.CalledProcessError) and error.stderr:
            print(error.stderr, file=sys.stderr)
        sys.exit(1)
