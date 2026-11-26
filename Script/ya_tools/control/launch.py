"""What a launched engine runs: the binary, the working directory, the environment.

None of those three is decided here. The artifact of the active configuration is
`ya_tools.build.targets.artifact` (a structured query of the configured graph), and the
environment a child gets is `ya_tools.build.workspace.child_env` (the SDK this checkout
actually links). A client that parsed `xmake show` text itself, or scanned SDK
directories for a version, would be a second answer next to the build package -- and a
stale artifact is indistinguishable from a build that never ran.

What stays here is the launch itself: the argv, and the two flags a tooling instance
never omits (a wall-clock ceiling and no focus).
"""

from __future__ import annotations

from contextlib import contextmanager
from dataclasses import dataclass
from pathlib import Path

from .instances import MODE_EDITOR

RUNTIME_TARGET = "ya-runtime"


MISSING_BUILD_PACKAGE = (
    "ya_tools.build is not importable from this checkout: the engine launch takes its "
    "artifact, its environment and its checkout lease from the production build package "
    "(Script/ya_tools/build).")


def build_package():
    """The production build package: `(targets, workspace)` from ya_tools.build.

    Resolved at the call rather than at import. This package is also imported by
    readers that only list instances, and a checkout without the build package should
    fail where a launch is attempted -- naming what is missing -- instead of failing to
    import the whole control plane.
    """
    try:
        from ya_tools.build import targets as build_targets
        from ya_tools.build import workspace as build_workspace
    except ImportError as exc:
        raise RuntimeError(MISSING_BUILD_PACKAGE) from exc
    return build_targets, build_workspace


def build_lease():
    """The build package's checkout lease (shared mode: reading a configured graph)."""
    try:
        from ya_tools.build import lease as build_lease_module
    except ImportError as exc:
        raise RuntimeError(MISSING_BUILD_PACKAGE) from exc
    return build_lease_module


@contextmanager
def reading_lease(workspace: Path | None = None, command: str = "control start"):
    """Hold the checkout read lease while the launch is resolved and the engine starts.

    Resolving the artifact reads the configured graph, and a configure running at the same
    time would answer for a tree that is being rewritten. Every entry that starts an engine
    therefore opens this, not just the CLI -- the lease is a property of the launch, and
    duplicating "remember to take it" per caller is how one of them gets forgotten.
    """
    lease = build_lease()
    root = Path(workspace) if workspace is not None else workspace_root()
    with lease.reading(command, checkout=root):
        yield


def workspace_root() -> Path:
    """The checkout this package belongs to (a worktree is its own root)."""
    return Path(build_package()[1].CHECKOUT)


def engine_environment() -> dict[str, str]:
    """The ambient environment plus the SDK this checkout builds against."""
    return build_package()[1].child_env()


def runtime_binary(*, target: str = RUNTIME_TARGET, override: str | Path | None = None) -> Path:
    """The artifact the active configuration produces, or the explicit override."""
    build_targets, _workspace = build_package()
    return Path(build_targets.artifact(target, override=override))


@dataclass(frozen=True)
class EngineLaunch:
    """Everything `Session.start` needs in order to exec one engine process."""

    binary: Path
    workspace: Path
    env: dict[str, str] | None = None


def default_launch(workspace: Path | None = None, *, env: dict[str, str] | None = None,
                   binary: Path | None = None, target: str = RUNTIME_TARGET) -> EngineLaunch:
    root = Path(workspace) if workspace is not None else workspace_root()
    return EngineLaunch(
        binary=Path(binary) if binary is not None else runtime_binary(target=target),
        workspace=root,
        env=engine_environment() if env is None else env,
    )


def launch_command(binary: Path, project: Path, mode: str, port: int | None, lifetime: float,
                   focus: bool, engine_args: tuple[str, ...] | list[str]) -> list[str]:
    """The argv an engine instance is started with.

    Two flags are not optional. `--max-lifetime-seconds` is the ceiling that keeps a
    forgotten tooling instance from holding the GPU and the port forever; `--no-focus`
    is the default because an instance launched to be driven must not take the desktop.
    A person who does want to look at it says so explicitly.
    """
    command = [str(binary), f"--ya-project={project}"]
    # No port flag by default: the editor listens on its own fixed port, so this
    # tool and a hand-launched editor agree without either side allocating one.
    if port is not None:
        command.append(f"--automation-control-port={int(port)}")
    if mode == MODE_EDITOR:
        command.append("--editor")
    command.append("--focus" if focus else "--no-focus")
    command.append(f"--max-lifetime-seconds={lifetime:g}")
    command.extend(str(argument) for argument in engine_args)
    return command
