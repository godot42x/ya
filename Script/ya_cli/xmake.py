"""Everything the commands forward to: xmake, the side tools, and the project argument.

Command bodies describe intent ("build this closure") instead of command lines; the
exact argv, the child-process environment and the .yaproject lookup live here.
"""

from __future__ import annotations

import os
import platform
import subprocess
import sys
from difflib import get_close_matches
from pathlib import Path

from . import SCRIPT_DIR, WORKSPACE_ROOT, fail


def is_darwin() -> bool:
    return platform.system() == "Darwin"


def build_subprocess_env() -> dict[str, str]:
    """The ambient environment, plus the repo-local Vulkan SDK on macOS.

    Only the loader search path is added, and an existing value is kept, so a build
    that already resolves Vulkan through its rpath is unaffected.
    """
    env = dict(os.environ)
    if is_darwin():
        sdk_lib = [
            str(path)
            for path in (WORKSPACE_ROOT / "Engine" / "ThirdParty" / "VulkanSDK").glob("*/macOS/lib")
            if path.is_dir()
        ]
        if sdk_lib:
            existing = env.get("DYLD_LIBRARY_PATH", "")
            env["DYLD_LIBRARY_PATH"] = ":".join(sorted(sdk_lib) + ([existing] if existing else []))
    return env


def run(cmd: list[str], *, cwd: Path = WORKSPACE_ROOT) -> None:
    subprocess.run(cmd, cwd=cwd, check=True, env=build_subprocess_env())


def capture(cmd: list[str]) -> str:
    return subprocess.run(
        cmd, cwd=WORKSPACE_ROOT, check=True, text=True, capture_output=True, env=build_subprocess_env()
    ).stdout


def normalize_engine_args(engine_args: list[str]) -> list[str]:
    return engine_args[1:] if engine_args[:1] == ["--"] else engine_args


def setup_workspace() -> None:
    run([sys.executable, str(SCRIPT_DIR / "setup_submodules.py")])
    run([sys.executable, str(SCRIPT_DIR / "setup_3rd_party.py")])
    if is_darwin():
        run([sys.executable, str(SCRIPT_DIR / "setup_vulkan_sdk_macos.py")])


def apply_config(mode: str, force: bool, config_args: list[str]) -> None:
    setup_workspace()
    if force:
        run(["xmake", "c"])
    run(["xmake", "f", "-c", "-y"])
    run(["xmake", "f", "-m", mode, "-y"])
    if config_args:
        run(["xmake", "f", *config_args])
    run(["xmake", "project", "-k", "compile_commands"])


def build_targets_for(project_path: Path | None, include_editor: bool) -> list[str]:
    """The targets a project needs, or the default host pair without one."""
    if project_path:
        cmd = [sys.executable, str(SCRIPT_DIR / "ya_bundle_tool.py"), "build-targets", "--project", str(project_path)]
        if include_editor:
            cmd.append("--editor")
        return [line.strip() for line in capture(cmd).splitlines() if line.strip()]
    return ["ya-runtime", "ya-game-editor"] if include_editor else ["ya-runtime"]


def build_targets(targets: list[str], build_args: list[str]) -> None:
    # xmake b takes one target per invocation (xmake 3.0.8).
    for target in targets:
        run(["xmake", "b", *build_args, target])


def run_runtime(project_path: Path | None, include_editor: bool, run_args: list[str], engine_args: list[str]) -> None:
    cmd = ["xmake", "r", *run_args, "ya-runtime"]
    if project_path:
        cmd.append(f"--ya-project={project_path}")
    if include_editor:
        cmd.append("--editor")
    run([*cmd, *engine_args])


def default_package_output(project_path: Path | None) -> Path:
    return WORKSPACE_ROOT / "Package" / (project_path.stem if project_path else "ya-runtime")


def _all_projects() -> list[Path]:
    """Every project descriptor in the checkout, minus collected packages."""
    return [
        path
        for path in WORKSPACE_ROOT.glob("**/*.yaproject")
        if "Engine/Saved/Package" not in path.as_posix() and not path.is_relative_to(WORKSPACE_ROOT / "Package")
    ]


def _did_you_mean(project: str) -> str:
    """The did-you-mean tail for a project nobody has, or empty when nothing is close."""
    name = Path(project).name
    wanted = name if "." in name else f"{name}.yaproject"
    projects = _all_projects()
    close = set(get_close_matches(wanted, [path.name for path in projects], n=3, cutoff=0.6))
    hits = sorted(path for path in projects if path.name in close)[:3]
    if not hits:
        return ""
    return "\n\ndid you mean:\n" + "\n".join(f"  {path.relative_to(WORKSPACE_ROOT)}" for path in hits)


def resolve_project(project: str | None, command: str) -> Path | None:
    """The project argument as a file, or None when the command can do without it.

    A bare name is the short form (`./ya re HelloMaterial`): it resolves to the one
    .yaproject that carries it, preferring the `Example/<name>/<name>.yaproject`
    layout the makefile used to spell out. Anything with a separator or a suffix is a
    path, taken relative to the checkout root.
    """
    if not project:
        return None

    if "/" not in project and "." not in project:
        matches = sorted(path for path in _all_projects() if path.name == f"{project}.yaproject")
        conventional = WORKSPACE_ROOT / "Example" / project / f"{project}.yaproject"
        if conventional in matches:
            return conventional
        if len(matches) == 1:
            return matches[0]
        if not matches:
            fail(command, f"no project named {project}{_did_you_mean(project)}")
        listing = "".join(f"\n  {path.relative_to(WORKSPACE_ROOT)}" for path in matches)
        fail(command, f"{project} matches {len(matches)} projects:{listing}")

    path = Path(project)
    if path.suffix == ".yamodule":
        fail(
            command,
            f"the project must be a .yaproject file, not a .yamodule: {project}\n\n"
            f".yamodule is a module manifest; run/package need the project descriptor."
            f"{_did_you_mean(project)}",
        )
    if path.suffix != ".yaproject":
        fail(command, f"the project must be a .yaproject file: {project}{_did_you_mean(project)}")
    resolved = (WORKSPACE_ROOT / path).resolve()
    if not resolved.is_file():
        fail(command, f"project not found: {project}{_did_you_mean(project)}")
    return resolved


def require_project(project: str | None, command: str) -> Path:
    path = resolve_project(project, command)
    if path is None:
        fail(command, f"{command} needs a project, e.g. ./ya {command} HelloMaterial")
    return path
