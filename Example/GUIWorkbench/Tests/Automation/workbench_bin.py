"""Locate the GUIWorkbench binary the way every other consumer does: ask the build system.

This used to walk `build/` and pick the newest file, preferring a `debug` path segment. That
answers "which GUIWorkbench is on disk" instead of "which one did THIS checkout configure" -- a
checkout configured for release would silently run a debug binary left over from another lane, and
a custom `--builddir` was invisible to the walk. The configured target's artifact is the same
answer XMake gives to every other tool.

YA_WORKBENCH_BIN overrides it for a hand-built binary (one run, one path, deliberately explicit).
"""

from __future__ import annotations

import os
import sys
from pathlib import Path

_SCRIPT_DIR = Path(__file__).resolve().parents[4] / "Script"
if str(_SCRIPT_DIR) not in sys.path:
    sys.path.insert(0, str(_SCRIPT_DIR))

from ya_tools.build import targets  # noqa: E402  (after sys.path: a script, not a package)

TARGET = "GUIWorkbench"


def find_workbench(workspace: str | None = None) -> str:
    """The configured GUIWorkbench binary, or an error that says how to get one."""
    override = os.environ.get("YA_WORKBENCH_BIN")
    try:
        return str(targets.artifact(TARGET, override=override))
    except targets.TargetQueryError as error:
        raise RuntimeError(str(error)) from error
