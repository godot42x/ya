"""The checkout a build happens in, and the child process every step runs as.

Three things used to be decided per script: where the project root is (so a checkout nested in
another project cannot silently build the OUTER one), what environment a child gets (the
repo-local Vulkan SDK, by one selection), and how an xmake invocation is spelled (the `-P`
position differs per subcommand -- `pin_*` below is the only place that knows).

The root is the module's own location, not a git query: a build tool that ships inside the
checkout already knows which checkout it belongs to, and `git rev-parse --show-toplevel` would
answer for whatever repository the caller happened to stand in.
"""

from __future__ import annotations

import os
import subprocess
from pathlib import Path

# The checkout root and the Script directory belong to the shared paths module: every tooling
# package needs them, and a second count of parent directories is a second answer that can disagree.
from ..paths import REPO_ROOT, SCRIPT_DIR
from ya_tools import launch  # the one place this tooling records a child process

CHECKOUT = REPO_ROOT
SCRIPT = SCRIPT_DIR


def base_env() -> dict[str, str]:
    """The ambient environment, unchanged.

    For queries that must not depend on the SDK selection -- the graph reader is one, because the
    selection is what reads the graph.
    """
    return dict(os.environ)


def child_env(base: dict[str, str] | None = None) -> dict[str, str]:
    """This checkout's build environment: the ambient one plus the SDK it actually links.

    Lazy import, because the SDK selection reads the configured graph, and the graph reader
    needs this module. At call time both are fully loaded.
    """
    from . import vulkan_sdk

    return vulkan_sdk.child_env(base)


def run(command: list[str], *, cwd: Path | None = None, env: dict[str, str] | None = None,
        check: bool = True) -> subprocess.CompletedProcess:
    return launch.run(list(command), cwd=str(cwd or CHECKOUT), check=check,
                          env=env if env is not None else child_env())


def capture_result(command: list[str], *, cwd: Path | None = None,
                   env: dict[str, str] | None = None) -> subprocess.CompletedProcess:
    """Run a command with its output captured, without judging its exit code.

    Queries need the output even when they fail (the failure text is the finding), so the caller
    decides, not this helper.
    """
    return launch.probe(list(command), cwd=str(cwd or CHECKOUT), check=False, text=True,
                          capture_output=True, env=env if env is not None else child_env())


def capture(command: list[str], *, cwd: Path | None = None,
            env: dict[str, str] | None = None) -> str:
    """Run a command and return its stdout. For queries whose answer is the output."""
    return launch.capture(list(command), cwd=str(cwd or CHECKOUT),
                          env=env if env is not None else child_env())


def pin_tail(args: list[str], checkout: Path | None = None) -> list[str]:
    """`xmake f` / `xmake project` want `-P` LAST: they take the subcommand first.

    Without `-P` xmake walks UP from the working directory, so a worktree checked out inside
    another project configures the outer one and only warns.
    """
    return [*args, "-P", str(checkout or CHECKOUT)]


def pin_head(argv: list[str], checkout: Path | None = None) -> list[str]:
    """`xmake -P <root> <build args...>`: the build command is IMPLIED, so no `b` may follow.

    A `b` handed to that form is read as a target name, which is why the build path builds its
    argv from the PREFIX only.
    """
    return ["xmake", "-P", str(checkout or CHECKOUT), *argv]
