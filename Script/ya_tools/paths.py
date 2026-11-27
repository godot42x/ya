"""Physical checkout paths shared by the installed tooling packages."""

from __future__ import annotations

import functools
import subprocess
from pathlib import Path

SCRIPT_DIR = Path(__file__).resolve().parent.parent
REPO_ROOT = SCRIPT_DIR.parent


@functools.lru_cache(maxsize=1)
def main_checkout() -> Path:
    """The checkout that owns the state every lane shares.

    A linked worktree's .git is a file pointing into the primary checkout, so
    `git rev-parse --git-common-dir` is the only query that answers "which directory is shared".
    Deriving it from REPO_ROOT's parent instead would be a second guess at the same layout, and
    REPO_ROOT is the LANE when a helper runs from one -- which is how a slot registry and an
    object cache ended up duplicated per worktree.

    Falls back to REPO_ROOT outside a git checkout, so a shipped copy still answers something.
    """
    try:
        # launch-ok: ya_tools.launch imports REPO_ROOT from this module, so routing through the
        # launcher here would be a circular import; this is one git query, not a child program.
        out = subprocess.run(
            ["git", "rev-parse", "--path-format=absolute", "--git-common-dir"],
            cwd=REPO_ROOT,
            capture_output=True,
            text=True,
            check=True,
        ).stdout.strip()
    except (OSError, subprocess.CalledProcessError):
        return REPO_ROOT
    return Path(out).parent if out else REPO_ROOT
