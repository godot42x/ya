"""The branches `./ya` can run: one table entry, one thin forward each.

A command is a pair of functions: `*_args` declares its arguments, the body turns
them into xmake calls or one of the `Script/` side tools. `cli.build_parser` walks
`command_table`, so the command list, the help and the aliases cannot drift apart.
"""

from __future__ import annotations

import argparse
import sys
from typing import Callable, NamedTuple

from . import SCRIPT_DIR, SUBCOMMAND_PARSERS, WORKSPACE_ROOT
from . import control, xmake


class Command(NamedTuple):
    name: str
    help: str
    configure: Callable[[argparse.ArgumentParser], None] | None
    run: Callable[[argparse.Namespace], None]
    aliases: tuple[str, ...] = ()


def command_table() -> tuple[Command, ...]:
    """The whole CLI surface, in the order `./ya` lists it.

    Built lazily so the table can sit at the top while the bodies it points at are
    defined below.
    """
    return (
        Command("cfg", "Configure prerequisites and xmake (deps, mode, compile_commands).", cfg_args, cfg),
        Command("setup", "Run the prerequisite setup scripts.", None, setup),
        Command("b", "Build one xmake target directly, with no project closure.", b_args, b),
        Command("r", "Build and run one xmake target directly.", r_args, r),
        Command("build", "Build ya-runtime or a project closure.", build_args, build),
        Command("run", "Build and run a project through ya-runtime.", run_args, run, ("rg",)),
        Command("run-editor", "Build and run ya-runtime in editor mode.", run_editor_args, run_editor, ("re",)),
        Command("package", "Build and collect a minimal package.", package_args, package),
        Command("test", "Build and run a GoogleTest target.", test_args, test),
        Command("ci", "Run the profile x linkage module-boundary matrix.", ci_args, ci),
        Command("vulkan-sdk-macos", "Install or refresh the shared macOS Vulkan SDK.", vulkan_sdk_args, vulkan_sdk),
        Command("control", "Drive a live engine instance (status/start/stop/call/mcp).", control.control_args, control.show_control_help),
        Command("help", "List every command, or print the full help of every command.", help_args, show_help),
    )


def add_common_build_flags(parser: argparse.ArgumentParser) -> None:
    parser.add_argument(
        "project", nargs="?", metavar="PROJECT", help="Project name, or path to a .yaproject file."
    )
    parser.add_argument("--force", action="store_true", help="Clean before build.")
    parser.add_argument("--config-arg", action="append", default=[], help="Extra argument forwarded to `xmake f`.")
    parser.add_argument("--build-arg", action="append", default=[], help="Extra argument forwarded to `xmake b`.")


def add_run_flags(parser: argparse.ArgumentParser) -> None:
    parser.add_argument("--run-arg", action="append", default=[], help="Extra argument forwarded to `xmake r`.")
    parser.add_argument("engine_args", nargs=argparse.REMAINDER, help="Arguments forwarded to ya-runtime after `--`.")


def apply_build_flags(args: argparse.Namespace) -> None:
    """The `--force` / `--config-arg` preamble shared by build, run and package."""
    if args.force:
        xmake.run(["xmake", "c"])
    if args.config_arg:
        xmake.run(["xmake", "f", *args.config_arg])
        xmake.run(["xmake", "project", "-k", "compile_commands"])


def cfg_args(parser: argparse.ArgumentParser) -> None:
    parser.add_argument("--mode", default="debug", choices=["debug", "releasedbg", "release", "profile"])
    parser.add_argument("--force", action="store_true", help="Clean before configure.")
    parser.add_argument("--config-arg", action="append", default=[], help="Extra argument forwarded to `xmake f`.")


def cfg(args: argparse.Namespace) -> None:
    xmake.apply_config(args.mode, args.force, args.config_arg)


def setup(args: argparse.Namespace) -> None:
    xmake.setup_workspace()


def b_args(parser: argparse.ArgumentParser) -> None:
    parser.add_argument("target", help="xmake target, e.g. ya-runtime or GUIWorkbench.")
    parser.add_argument("xmake_args", nargs=argparse.REMAINDER, help="Extra arguments forwarded to `xmake b`.")


def b(args: argparse.Namespace) -> None:
    # xmake wants its own options before the target (`xmake b -r ya-engine`).
    xmake.run(["xmake", "b", *xmake.normalize_engine_args(args.xmake_args), args.target])


def r_args(parser: argparse.ArgumentParser) -> None:
    parser.add_argument("target", help="xmake target, e.g. GUIWorkbench or ya-testing.")
    parser.add_argument("engine_args", nargs=argparse.REMAINDER, help="Arguments forwarded to the target after `--`.")


def r(args: argparse.Namespace) -> None:
    xmake.run(["xmake", "b", args.target])
    xmake.run(["xmake", "r", args.target, *xmake.normalize_engine_args(args.engine_args)])


def build_args(parser: argparse.ArgumentParser) -> None:
    add_common_build_flags(parser)
    parser.add_argument("--editor", action="store_true", help="Also build ya-game-editor alongside the host runtime.")


def build(args: argparse.Namespace) -> None:
    project = xmake.resolve_project(args.project, "build")
    apply_build_flags(args)
    xmake.build_targets(xmake.build_targets_for(project, args.editor), args.build_arg)


def run_args(parser: argparse.ArgumentParser) -> None:
    add_common_build_flags(parser)
    add_run_flags(parser)


def run(args: argparse.Namespace) -> None:
    _run(args, editor=False)


def run_editor_args(parser: argparse.ArgumentParser) -> None:
    add_common_build_flags(parser)
    add_run_flags(parser)


def run_editor(args: argparse.Namespace) -> None:
    _run(args, editor=True)


def _run(args: argparse.Namespace, *, editor: bool) -> None:
    # `rg`/`re` land here too, so the error names the spelling that was typed.
    project = xmake.require_project(args.project, args.command)
    apply_build_flags(args)
    xmake.build_targets(xmake.build_targets_for(project, editor), args.build_arg)
    xmake.run_runtime(project, editor, args.run_arg, xmake.normalize_engine_args(args.engine_args))


def package_args(parser: argparse.ArgumentParser) -> None:
    add_common_build_flags(parser)
    parser.add_argument("--editor", action="store_true", help="Also package editor-side modules.")
    parser.add_argument("--output", help="Package output directory, relative to the repo root.")
    parser.add_argument("--smoke-run", action="store_true", help="Run the packaged runtime once after bundling.")


def package(args: argparse.Namespace) -> None:
    project = xmake.require_project(args.project, "package")
    apply_build_flags(args)
    xmake.build_targets(xmake.build_targets_for(project, args.editor), args.build_arg)
    output = (WORKSPACE_ROOT / args.output).resolve() if args.output else xmake.default_package_output(project)
    cmd = [sys.executable, str(SCRIPT_DIR / "ya_bundle_tool.py"), "package", "--project", str(project), "--output", str(output)]
    if args.editor:
        cmd.append("--editor")
    if args.smoke_run:
        cmd.append("--smoke-run")
    xmake.run(cmd)


def test_args(parser: argparse.ArgumentParser) -> None:
    parser.add_argument("--target", default="ya", help="Base test target name, e.g. ya -> ya-testing.")
    parser.add_argument("--filter", help="GoogleTest filter.")
    parser.add_argument("--force", action="store_true", help="Clean before build.")
    parser.add_argument("--build-arg", action="append", default=[], help="Extra argument forwarded to `xmake b`.")


def test(args: argparse.Namespace) -> None:
    target = f"{args.target}-testing"
    if args.force:
        xmake.run(["xmake", "c"])
    xmake.run(["xmake", "b", *args.build_arg, target])
    cmd = ["xmake", "r", target]
    if args.filter:
        cmd.append(f"--gtest_filter={args.filter}")
    xmake.run(cmd)


# Each cell is an ordered list of steps: ("script", name, *args) runs a repo side
# tool, anything else is the argv after `xmake`. The order is the cell's build and
# run sequence, so it is written out rather than derived.
CI_CELLS: dict[str, tuple[tuple[str, ...], ...]] = {
    "engine-shared": (
        ("f", "-c", "-m", "debug", "--ya_profile=engine", "--ya_linkage=shared", "-y"),
        ("f", "-m", "debug", "--ya_profile=engine", "--ya_linkage=shared", "-y"),
        ("b", "-r", "ya-engine"),
        ("b", "ya-testing"),
        ("b", "ya-gui-closure-test"),
        ("b", "ya-gui-widgets-test"),
        ("b", "ya-ecs-core-test"),
        ("b", "ya-resource-core-test"),
        ("b", "ya-resource-runtime-closure-test"),
        ("b", "ya-rhi-vulkan-smoke"),
        ("b", "ya-render-3d-test"),
        ("b", "ya-gui-workbench-workspace-test"),
        ("r", "ya-testing"),
        ("r", "ya-resource-runtime-closure-test"),
        ("r", "ya-rhi-vulkan-smoke"),
        ("r", "ya-gui-widgets-test"),
        ("r", "ya-gui-workbench-workspace-test"),
        ("script", "ya_module_lint.py"),
    ),
    "engine-monolith": (
        ("f", "-c", "-m", "debug", "--ya_profile=engine", "--ya_linkage=monolith", "-y"),
        ("f", "-m", "debug", "--ya_profile=engine", "--ya_linkage=monolith", "-y"),
        ("b", "-r", "ya-runtime"),
        ("b", "-r", "ya-editor"),
        ("b", "ya-runtime"),
        ("b", "HelloMaterial"),
    ),
    "gui-shared": (
        ("f", "-c", "-m", "debug", "--ya_profile=gui", "--ya_linkage=shared", "-y"),
        ("f", "-m", "debug", "--ya_profile=gui", "--ya_linkage=shared", "-y"),
        ("b", "-r", "ya-gui-framework"),
        ("b", "-r", "ya-gui-minimal-host"),
        ("b", "-r", "GUIWorkbench"),
        ("b", "ya-gui-closure-test"),
        ("b", "ya-gui-widgets-test"),
        ("b", "ya-gui-headless-host-test"),
        ("b", "ya-gui-workbench-workspace-test"),
        ("r", "ya-gui-closure-test"),
        ("r", "ya-gui-widgets-test"),
        ("r", "ya-gui-headless-host-test"),
        ("r", "ya-gui-workbench-workspace-test"),
        ("r", "GUIWorkbench", "--smoke-actions"),
        ("script", "gui_workbench_gate.py", "--skip-build", "--skip-gpu"),
    ),
    "gui-monolith": (
        ("f", "-c", "-m", "debug", "--ya_profile=gui", "--ya_linkage=monolith", "-y"),
        ("f", "-m", "debug", "--ya_profile=gui", "--ya_linkage=monolith", "-y"),
        ("b", "-r", "ya-gui-minimal-host"),
        ("b", "-r", "GUIWorkbench"),
    ),
}


def ci_args(parser: argparse.ArgumentParser) -> None:
    parser.add_argument(
        "--group", default="all", choices=[*CI_CELLS, "all"], help="Matrix cell to run; `all` runs every cell."
    )


def ci(args: argparse.Namespace) -> None:
    # Build-free gates first: a stale docs index, a chrome key with no table entry
    # or an uncheckoutable path should fail before the first compile.
    for script in ("ya_agent_docs_lint.py", "editor_locale_lint.py", "path_lint.py"):
        _ci_script(script)
    for name, steps in CI_CELLS.items():
        if args.group not in ("all", name):
            continue
        print(f"== {name.replace('-', ' + ')} ==")
        for step in steps:
            if step[0] == "script":
                _ci_script(*step[1:])
            else:
                xmake.run(["xmake", *step])
    print("CI matrix OK")


def _ci_script(script: str, *args: str) -> None:
    xmake.run([sys.executable, str(SCRIPT_DIR / script), *args])


def vulkan_sdk_args(parser: argparse.ArgumentParser) -> None:
    parser.add_argument("--version", help="Requested Vulkan SDK version.")
    parser.add_argument("--force", action="store_true", help="Reinstall even if already present.")


def vulkan_sdk(args: argparse.Namespace) -> None:
    cmd = [sys.executable, str(SCRIPT_DIR / "setup_vulkan_sdk_macos.py")]
    cmd += ["--version", args.version] if args.version else ["--latest"]
    if args.force:
        cmd.append("--force")
    xmake.run(cmd)


def help_args(parser: argparse.ArgumentParser) -> None:
    parser.add_argument("--all", action="store_true", help="Also print the full help of every command.")


def show_help(args: argparse.Namespace) -> None:
    # Imported here on purpose: `cli` is assembled from this module's table.
    from .cli import build_parser

    build_parser().print_help()
    if args.all:
        for command in command_table():
            print(SUBCOMMAND_PARSERS[command.name].format_help())
