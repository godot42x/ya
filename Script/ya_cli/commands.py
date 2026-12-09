"""The branches `./ya` can run: one table entry, one thin forward each.

A command is a pair of functions: `*_args` declares its arguments, the body turns
them into xmake calls or one of the `Script/` side tools. `cli.build_parser` walks
`command_table`, so the command list, the help and the aliases cannot drift apart.
"""

from __future__ import annotations

import argparse
import subprocess
import sys
from pathlib import Path
from typing import Callable, NamedTuple

from ya_tools.build import lease, service, targets, wasm, workspace
from ya_tools.build import cache as object_cache

from . import SCRIPT_DIR, SUBCOMMAND_PARSERS, WORKSPACE_ROOT, fail
from . import config_report, control, xmake
from ya_tools import checks, environment, testing
from ya_tools import image_diff, logscan, shot
from ya_tools import launch  # the one place this tooling records a child process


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
        Command("setup", "Prepare this checkout: locked Python environment, commit hook, submodules/SDK.", setup_args, setup),
        Command("doctor", "Report what this machine is ready for; changes nothing, installs nothing.", doctor_args, doctor),
        Command("b", "Build one xmake target directly, with no project closure.", b_args, b),
        Command("r", "Build and run one xmake target directly.", r_args, r),
        Command("build", "Build ya-runtime or a project closure.", build_args, build),
        Command("run", "Build and run a project through ya-runtime.", run_args, run, ("rg",)),
        Command("run-editor", "Build and run ya-runtime in editor mode.", run_editor_args, run_editor, ("re",)),
        Command("package", "Build and collect a minimal package.", package_args, package),
        Command("test", "Run a GoogleTest target, or a script suite (--suite).", test_args, test),
        Command("shot", "Render one scene once and keep the screenshot, pinned to a recipe.", shot_args, shot_run),
        Command("image-diff", "Compare two PNG screenshots; the exit code gates the difference.", image_diff_args, image_diff_run),
        Command("sequence", "Record an authored sequence frame by frame.", sequence_args, sequence_run),
        Command("shadow", "Measure the stability of a recorded frame sequence.", shadow_args, shadow_run),
        Command("ci", "Run the profile x linkage module-boundary matrix.", ci_args, ci),
        Command("lint", "Run the build-free checks; the same table ci gates with.", lint_args, lint),
        Command("verify", "Run every gate at once (lint + full test) and judge them as one result.",
                verify_args, verify),
        Command("log", "Reduce a run to the signatures a reader must act on.", log_args, log_run),
        Command(
            "vulkan-sdk",
            "Install or refresh the shared Vulkan SDK (macOS, Windows).",
            vulkan_sdk_args,
            vulkan_sdk,
            ("vulkan-sdk-macos", "vulkan-sdk-windows"),
        ),
        Command("cache", "Inspect, trim or clear this checkout's object cache.", cache_args, cache_cmd),
        Command("asset", "Inspect, check, move or remove an asset through the dependency graph.", asset_args, asset),
        Command("control", "Drive a live engine instance (status/start/stop/call/mcp).", control.control_args, control.show_control_help),
        Command("help", "List every command, or print the full help of every command.", help_args, show_help),
    )


ASSET_VERBS = ("where", "inspect", "check", "mv", "rm", "import", "settings", "deps", "types")

# The roots `./ya asset check` walks with no explicit --content-root: every project the
# engine ships with, plus the engine content a project may declare into. This list is
# a convenience for the human entry point, not a rule the operations know: they take
# one content root and derive the engine mounts from it (AssetOperations::FOptions).
ASSET_PROJECT_GLOB = "Example/*/*.yaproject"
ASSET_ENGINE_CONTENT = "Engine/Content"


def asset_args(parser: argparse.ArgumentParser) -> None:
    parser.add_argument("asset_command", metavar="COMMAND", choices=ASSET_VERBS,
                        help="where: forward edges and referencers of one asset or document; "
                             "inspect: explain one asset file (type, size, import settings, sub-resources) without importing; "
                             "check: every contract 6.1 finding under a content root; "
                             "mv: move an asset (dry-run unless --apply); rm: remove an asset; "
                             "import: build its Derived generation; settings: read or merge a source asset's import settings.")
    parser.add_argument("operands", metavar="ARG", nargs="*",
                        help="where/rm: <uuid|path>; mv: <source> <target>.",)
    parser.add_argument("--content-root", dest="content_root", metavar="DIR", default=None,
                        help="Content root the declared spellings resolve through.")
    parser.add_argument("--project", dest="project", metavar="FILE", default=None,
                        help="Project descriptor whose contentDir names the content root.")
    parser.add_argument("--engine-root", dest="engine_root", metavar="DIR", default=None,
                        help="Engine directory Engine content resolves through.")
    parser.add_argument("--apply", action="store_true",
                        help="mv: write the move instead of printing the plan; settings: reimport after writing.")
    parser.add_argument("--set", dest="settings_json", metavar="JSON", default=None,
                        help="settings: JSON object of import settings to merge, e.g. '{\"colorSpace\":\"linear\"}'.")
    parser.add_argument("--force", action="store_true", help="rm/import: override the current generation/referencers.")
    parser.add_argument("--all", action="store_true", help="import: import every registered source under the root.")
    parser.add_argument("--derived-root", dest="derived_root", metavar="DIR", default=None,
                        help="Derived cache root (defaults to the workspace Derived/).")
    parser.add_argument("--root", dest="roots", action="append", default=[],
                        help="deps: extra closure root (repeatable).")
    parser.add_argument("--project-root", dest="project_root", metavar="DIR", default=None,
                        help="deps: project root; its Content/ is the content root.")
    parser.add_argument("--workspace-root", dest="workspace_root", metavar="DIR", default=None,
                        help="deps: checkout root used for workspacePath.")
    parser.add_argument("--json", dest="json_path", metavar="FILE", default=None,
                        help="deps/types: write JSON here instead of stdout.")
    parser.add_argument("--build-arg", action="append", default=[], help="Extra argument forwarded to `xmake b`.")


def _asset_invoke(argv: list[str]) -> int:
    """Run the operations binary; the tool decides, this command only forwards.

    The binary links the engine aggregate (the scan classifies reflected components),
    so it runs with the checkout build environment rather than a bare shell one.
    """
    env = workspace.child_env()
    # cwd is the checkout, not wherever the launcher was called from: the content root
    # spellings this command passes are relative to it.
    return launch.run([str(targets.artifact("ya-asset")), *argv], cwd=WORKSPACE_ROOT, env=env).returncode


def _asset_projects() -> list[str]:
    return [str(path.relative_to(WORKSPACE_ROOT)) for path in sorted(WORKSPACE_ROOT.glob(ASSET_PROJECT_GLOB))]


def _asset_engine_root() -> str:
    return str(WORKSPACE_ROOT / "Engine")


def asset(args: argparse.Namespace) -> None:
    # Build first: the operations are compiled into the binary, and a stale one would
    # answer for yesterday's contracts. Quiet, because this command's output is data.
    with lease.held("asset " + args.asset_command):
        service.build(["-q", *args.build_arg, "ya-asset"])

    common = ["--engine-root", args.engine_root or _asset_engine_root()]
    if args.derived_root:
        common += ["--derived-root", args.derived_root]
    if args.workspace_root:
        common += ["--workspace-root", args.workspace_root]
    if args.json_path:
        common += ["--json", args.json_path]
    if args.asset_command == "types":
        raise SystemExit(_asset_invoke(["types", *common]))
    if args.asset_command == "import" and args.all and not (args.content_root or args.project or args.project_root):
        # Project discovery belongs here: the native CLI only answers for the
        # root it was given, while every workspace traversal shares this one
        # sorted project list.
        failed = 0
        for project in _asset_projects():
            command = ["import", "--project", project, "--all"]
            if args.force:
                command.append("--force")
            if _asset_invoke([*command, *common]) != 0:
                failed += 1
        command = ["import", "--content-root", ASSET_ENGINE_CONTENT, "--all"]
        if args.force:
            command.append("--force")
        if _asset_invoke([*command, *common]) != 0:
            failed += 1
        if failed:
            print(f"[asset] {failed} content root(s) failed to import", file=sys.stderr)
        raise SystemExit(1 if failed else 0)
    if args.asset_command != "check" or args.content_root or args.project or args.project_root:
        command = [args.asset_command, *args.operands]
        if args.project:
            command += ["--project", args.project]
        elif args.project_root:
            command += ["--project-root", args.project_root]
        elif args.content_root:
            command += ["--content-root", args.content_root]
        elif not (args.asset_command == "import" and args.all):
            print("ya asset: --project or --content-root is required", file=sys.stderr)
            raise SystemExit(2)
        if args.asset_command == "mv" and args.apply:
            command += ["--apply"]
        if args.asset_command == "settings":
            if args.settings_json is not None:
                command += ["--set", args.settings_json]
            if args.apply:
                command += ["--apply"]
        if args.asset_command == "rm" and args.force:
            command += ["--force"]
        if args.asset_command == "import":
            if args.all:
                command += ["--all"]
            if args.force:
                command += ["--force"]
        if args.asset_command == "deps":
            for root in args.roots:
                command += ["--root", root]
        raise SystemExit(_asset_invoke([*command, *common]))

    failed = 0
    for project in _asset_projects():
        if _asset_invoke(["check", "--project", project, *common]) != 0:
            failed += 1
    if _asset_invoke(["check", "--content-root", ASSET_ENGINE_CONTENT, *common]) != 0:
        failed += 1
    if failed:
        print(f"[asset] {failed} content root(s) reported errors", file=sys.stderr)
    raise SystemExit(1 if failed else 0)


def add_owner_flags(parser: argparse.ArgumentParser) -> None:
    parser.add_argument(
        "--claim-owner", dest="claim_owner", action="store_true",
        help="Take ownership of this checkout for the current identity before running (the takeover is "
             "appended to build/.locks/checkout-owner.log). Put it before a positional target.",
    )


def add_common_build_flags(parser: argparse.ArgumentParser) -> None:
    parser.add_argument(
        "project", nargs="?", metavar="PROJECT", help="Project name, or path to a .yaproject file."
    )
    parser.add_argument("--force", action="store_true", help="Clean before build.")
    parser.add_argument("--config-arg", action="append", default=[], help="Extra argument forwarded to `xmake f`.")
    parser.add_argument("--build-arg", action="append", default=[], help="Extra argument forwarded to `xmake b`.")
    add_owner_flags(parser)


def add_run_flags(parser: argparse.ArgumentParser) -> None:
    parser.add_argument("--run-arg", action="append", default=[], help="Extra argument forwarded to `xmake r`.")
    parser.add_argument("engine_args", nargs=argparse.REMAINDER, help="Arguments forwarded to ya-runtime after `--`.")


def apply_build_flags(args: argparse.Namespace) -> None:
    """The `--force` / `--config-arg` preamble shared by build, run and package.

    Both branches RECONFIGURE this checkout, so they hold the same lease `cfg` holds: the
    configure state is per checkout and a build starting mid-sequence would read a half-written
    one. The command that follows acquires it again afterwards, which is exactly why it is
    reentrant.
    """
    if not args.force and not args.config_arg:
        return
    with lease.held(args.command + " configure"):
        if args.force:
            xmake.run(["xmake", "c"])
        if args.config_arg:
            # -P pins the project: xmake otherwise walks UP from the working directory and configures
            # whatever project it finds there, so a checkout nested inside another would silently
            # write the outer project's .xmake/. Verified: `f` and `project` take -P last; only the
            # build command takes it first (and then no `b`, which would read as a target).
            xmake.run(workspace.pin_tail(["xmake", "f", *args.config_arg]))
            xmake.run(workspace.pin_tail(["xmake", "project", "-k", "compile_commands"]))
        # Before publishing: the debugger env and every cached target answer key on this counter.
        lease.note_configure()
        service.publish_debug_env()


def cfg_args(parser: argparse.ArgumentParser) -> None:
    parser.add_argument(
        "--mode",
        default=None,
        choices=["debug", "releasedbg", "release", "profile"],
        help="Build mode; defaults to the mode this checkout is already configured with.",
    )
    parser.add_argument("--force", action="store_true", help="Clean before configure.")
    parser.add_argument("--config-arg", action="append", default=[], help="Extra argument forwarded to `xmake f`.")
    parser.add_argument(
        "--show",
        action="store_true",
        help="Print what this checkout will build -- each option's effective value, its declared default and "
        "where the value came from -- then exit WITHOUT configuring. Pair with --config-arg to preview a change.",
    )
    parser.add_argument(
        "--show-json",
        action="store_true",
        help="Same read-only report as --show, as JSON (active plat/arch/mode, cache file, per-option evidence). "
        "Never configures either.",
    )
    add_owner_flags(parser)


def _explicit_options(config_args: list[str]) -> dict[str, str]:
    """The option=value pairs named on this command line, so --show can label them 'explicit'.

    Parsed rather than forwarded: --show must not configure anything, and xmake would apply them.
    """
    explicit: dict[str, str] = {}
    for argument in config_args:
        text = argument.lstrip("-")
        key, separator, value = text.partition("=")
        if separator and key.startswith("ya_"):
            explicit[key] = value
    return explicit


def cfg(args: argparse.Namespace) -> None:
    if args.show or args.show_json:
        # Read-only report: it answers "what will a build here use, and why", which is the question a
        # failing build asks too late. It never reconfigures, so it is safe to run at any moment.
        if args.claim_owner:
            lease.claim_owner(command="cfg --show")
        explicit = _explicit_options(args.config_arg)
        print(config_report.render_json(explicit) if args.show_json else config_report.render(explicit))
        return
    if args.mode is None:
        # Re-running cfg used to reset the tree to debug: a full rebuild that also changes what the
        # tests and the export gate read. Keep the configured mode unless the caller names one.
        declarations = config_report.declared_options()
        facts = config_report.probe_project([declaration.name for declaration in declarations])
        # A checkout with no config yet: release is what the gates read, and what ships. debug
        # stays a deliberate choice (`--mode debug`), not something a first `cfg` lands you in.
        args.mode = facts.mode or "release"
        print(f"[cfg] no --mode given; keeping the configured mode: {args.mode}")
    xmake.apply_config(args.mode, args.force, args.config_arg)


def setup_args(parser: argparse.ArgumentParser) -> None:
    parser.add_argument("--no-extras", dest="no_extras", action="store_true",
                        help="Install only the dependencies a build needs, without the visual-verification group.")


def setup(args: argparse.Namespace) -> None:
    # A fresh checkout has nobody to ask: setup is the ONE entry point allowed to claim it by
    # default. It never takes a checkout from another identity -- that stays an explicit
    # `--claim-owner` on a build command.
    lease.ensure_owner(command="setup")
    # Order matters: the Python environment is what the shader generators and the check
    # scripts run in, and it is the step that can FAIL for a reason worth reading first
    # (no uv, a stale lock). Everything after it is submodules, third-party trees and the
    # macOS SDK link -- slow, but they only ever help the build.
    environment.sync(extras=not args.no_extras)
    _install_commit_hook()
    xmake.setup_workspace()


def _install_commit_hook() -> None:
    # The hook body is tracked (.githooks/commit-msg) but git only runs it when this clone
    # points core.hooksPath at it, which is per-clone local state no clone carries. Setup is
    # the one place that finishes that install, so "remember to run the installer" stops
    # being a rule anyone has to know.
    xmake.run([sys.executable, "-m", "ya_tools.environment.install_git_hooks"])


def doctor_args(parser: argparse.ArgumentParser) -> None:
    parser.add_argument("--json", action="store_true", help="Machine-readable report instead of lines.")


def doctor(args: argparse.Namespace) -> None:
    # Read-only by construction: every probe asks, none installs. A checker that repairs
    # what it finds cannot be run on a machine you are unsure about.
    if environment.doctor(as_json=args.json):
        raise SystemExit(1)


def b_args(parser: argparse.ArgumentParser) -> None:
    parser.add_argument("target", help="xmake target, e.g. ya-runtime or GUIWorkbench.")
    parser.add_argument("xmake_args", nargs=argparse.REMAINDER, help="Extra arguments forwarded to `xmake b`.")
    add_owner_flags(parser)


def b(args: argparse.Namespace) -> None:
    # xmake wants its own options before the target (`xmake b -r ya-engine`), which is also the
    # argv shape the build service takes: a direct target build is not a lesser kind of build, and
    # it must produce the same proof the capability gate reads.
    code = service.build([*xmake.normalize_engine_args(args.xmake_args), args.target])
    if code != 0:
        raise SystemExit(code)


def r_args(parser: argparse.ArgumentParser) -> None:
    parser.add_argument("target", help="xmake target, e.g. GUIWorkbench or ya-testing.")
    parser.add_argument("engine_args", nargs=argparse.REMAINDER, help="Arguments forwarded to the target after `--`.")


def r(args: argparse.Namespace) -> None:
    # One transaction: `xmake r` builds again (a no-op right after the build above), and a configure
    # landing between the two would swap the binary under the run.
    with lease.held("r " + args.target):
        code = service.build([args.target])
        if code != 0:
            raise SystemExit(code)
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
    add_web_run_flags(parser)


def add_web_run_flags(parser: argparse.ArgumentParser) -> None:
    parser.add_argument("--platform", choices=("native", "web"), default="native",
                        help="web builds the wasm package, then serves it on 127.0.0.1 so a browser can open it.")
    parser.add_argument("--port", type=int, default=8080,
                        help="Port for --platform web (default 8080; 0 picks a free one).")


def run(args: argparse.Namespace) -> None:
    _run(args, editor=False)


def run_editor_args(parser: argparse.ArgumentParser) -> None:
    add_common_build_flags(parser)
    add_run_flags(parser)


def run_editor(args: argparse.Namespace) -> None:
    _run(args, editor=True)


WEB_RUN_VALUE_FLAGS = {"--platform": "platform", "--port": "port"}


def _absorb_trailing_web_flags(args: argparse.Namespace) -> None:
    """Recover our own flags from engine_args, so both orders work.

    `run` keeps everything after the project for the engine (REMAINDER), which is right for `--exit-after-frame`
    and wrong for the flags this command itself defines: `./ya run Game --platform web` would otherwise start a
    desktop runtime with two arguments it cannot parse. These flags are unambiguous, so they are taken back.
    """
    kept: list[str] = []
    pending = args.engine_args
    index = 0
    while index < len(pending):
        token = pending[index]
        if token in WEB_RUN_VALUE_FLAGS and index + 1 < len(pending):
            attribute = WEB_RUN_VALUE_FLAGS[token]
            setattr(args, attribute, int(pending[index + 1]) if attribute == "port" else pending[index + 1])
            index += 2
            continue
        kept.append(token)
        index += 1
    args.engine_args = kept


def _run(args: argparse.Namespace, *, editor: bool) -> None:
    # `rg`/`re` land here too, so the error names the spelling that was typed.
    _absorb_trailing_web_flags(args)
    project = xmake.require_project(args.project or "HelloMaterial", args.command)
    if getattr(args, "platform", "native") == "web":
        # A browser run IS the packaged product: same build, same page, same manifest. Serving the package it just
        # built is what makes "run" mean the same thing on both platforms instead of a second, drifting code path.
        if editor:
            fail(args.command, "--platform web ships the game runtime only; the editor stays desktop-side.")
        output = xmake.default_package_output(project)
        _package_web(project, output, args)
        _serve_package(output, args.port)
        return
    apply_build_flags(args)
    with lease.held("run " + (project.stem if project else "host")):
        xmake.build_targets(xmake.build_targets_for(project, editor), args.build_arg)
        previous = logscan.newest_log()
        xmake.run_runtime(project, editor, args.run_arg, xmake.normalize_engine_args(args.engine_args))
        # A run is over, and what it said is the only part a reader cannot re-observe.
        # Report it here so nobody has to remember to look, and so a warning that
        # fired once at startup cannot scroll away unnoticed.
        _report_run_log(previous)


def _report_run_log(previous: Path | None) -> None:
    """Summarise the log this run produced, when it produced a new one."""
    current = logscan.newest_log()
    if current is None or current == previous:
        return
    try:
        report = logscan.scan(current)
    except OSError:
        return
    print("")
    print("[run] " + logscan.render(report, show_noise=False))


def package_args(parser: argparse.ArgumentParser) -> None:
    add_common_build_flags(parser)
    parser.add_argument("--editor", action="store_true", help="Also package editor-side modules.")
    parser.add_argument("--output", help="Package output directory, relative to the repo root.")
    parser.add_argument("--smoke-run", action="store_true", help="Run the packaged runtime once after bundling.")
    parser.add_argument("--platform", choices=("native", "web"), default="native",
                        help="web ships a static directory (index.html + emscripten artifacts); native ships binaries.")


WEB_BUILD_DIR = WORKSPACE_ROOT / "build" / "web"


def _run_step(command: list[str], what: str, env: dict[str, str]) -> None:
    """Run one step of a long transaction, naming it when it fails.

    The wasm build is minutes long and its own output is buffered behind a build log; silence
    before a slow step reads as a hang, and a hang is what a user reports.
    """
    print(f"[web] {what}")
    result = launch.run(command, cwd=xmake.WORKSPACE_ROOT, env=env)
    if result.returncode != 0:
        fail("package", f"{what} failed with exit {result.returncode}: " + " ".join(command))


def _package_web(project, output, args) -> None:
    """Build the shippable wasm artifacts, then package them, then put the checkout back.

    The configure state (.xmake/** and compile_commands.json) is SNAPSHOT here and RESTORED in the finally block, with
    the restore verified by re-reading the tree. `-o` moves the artefacts only -- xmake still writes its state into the
    checkout, so without this a web package would leave every later native build configured for wasm and failing
    somewhere else entirely. The mechanism is the wasm proof module's, not a second implementation.
    """
    # The configure state is per CHECKOUT and this is its longest reader: configure for wasm ->
    # build -> collect the package -> restore. Holding the checkout lease for the whole transaction
    # is what makes "restore" mean anything -- no other step can reconfigure the tree in between,
    # and the nested build reaches it through the token rather than deadlocking on it.
    with lease.held("package --platform web"):
        env = wasm.environment(require_node=True)
        state = wasm.ConfigureState()
        snapshot = state.capture()
        try:
            # "f" and -P last, exactly as the proof module configures it: without -P, xmake walks UP from the cwd and
            # a checkout nested inside another project silently configures the outer one.
            modules = [name for name in xmake.build_targets_for(project, False) if name != "ya-runtime"]
            configure = [*wasm.CONFIGURE_ARGS, "--ya_capability=gles3",
                         "--ya_web_modules=" + ",".join(modules), "-o", str(WEB_BUILD_DIR), *args.config_arg,
                         "-P", str(WORKSPACE_ROOT)]
            _run_step(["xmake", "f", *configure],
                      "configuring the wasm build (this checkout is put back when it finishes)", env)
            # In-process change of truth: everything cached about targets is now the native answer
            # to a wasm question, and the nested build below must read the wasm graph.
            lease.note_configure()
            build_arguments = (["-r"] if args.force else []) + list(args.build_arg) + ["ya-runtime"]
            _run_step([sys.executable, str(SCRIPT_DIR / "agent" / "ya_build.py"), *build_arguments],
                      "building ya-runtime for wasm; a first build takes minutes, incremental ones are quick", env)
            version = wasm.version(env)

            cmd = [sys.executable, "-m", "ya_tools.package.bundle", "package",
                   "--project", str(project), "--output", str(output), "--platform", "web",
                   "--emsdk-version", version]
            if getattr(args, "smoke_run", False):
                cmd.append("--smoke-run")
            _run_step(cmd, "collecting the package directory", env)
        finally:
            # Raises if the checkout is not byte-identical to the snapshot: a run that leaves this
            # tree configured for wasm is not a passing run, whatever the package looked like.
            try:
                state.restore(snapshot)
            except wasm.ConfigureRestoreError as error:
                fail("package", str(error))
            finally:
                # Whatever the tree holds now, it is not what the cached answers describe.
                lease.note_configure()



def _serve_package(root, port: int) -> None:
    """Serve a built web package the way a static host would, and block until interrupted.

    The page fetches its artifacts and its file list over HTTP, so a file:// page cannot run the package at all.
    This is the smallest server that satisfies the package's own contract, with the MIME mapping its probe checks.
    """
    import functools
    import http.server

    http.server.SimpleHTTPRequestHandler.extensions_map[".wasm"] = "application/wasm"

    class Quiet(http.server.SimpleHTTPRequestHandler):
        def log_message(self, fmt, *args):
            return

    try:
        httpd = http.server.ThreadingHTTPServer(("127.0.0.1", port), functools.partial(Quiet, directory=str(root)))
    except OSError as error:
        fail("run", f"cannot serve the web package on port {port}: {error}")
        return
    with httpd:
        print(f"[web] serving {root}")
        print(f"[web] open http://127.0.0.1:{httpd.server_address[1]}/ in a browser; Ctrl+C stops the server")
        try:
            httpd.serve_forever()
        except KeyboardInterrupt:
            print("[web] stopped")


def package(args: argparse.Namespace) -> None:
    with lease.held("package " + args.platform):
        project = xmake.require_project(args.project, "package")
        output = (WORKSPACE_ROOT / args.output).resolve() if args.output else xmake.default_package_output(project)
        if args.platform == "web":
            _package_web(project, output, args)
            return
        apply_build_flags(args)
        package_targets = xmake.build_targets_for(project, args.editor)
        if "ya-asset" not in package_targets:
            package_targets.append("ya-asset")
        xmake.build_targets(package_targets, args.build_arg)
        cmd = [sys.executable, "-m", "ya_tools.package.bundle", "package", "--project", str(project), "--output", str(output)]
        if args.editor:
            cmd.append("--editor")
        if args.smoke_run:
            cmd.append("--smoke-run")
        if args.platform != "native":
            cmd.extend(["--platform", args.platform])
        xmake.run(cmd)


def shot_args(parser: argparse.ArgumentParser) -> None:
    add_common_build_flags(parser)
    parser.add_argument("project", help="Project name or path to a .yaproject file.")
    parser.add_argument("--scene", required=True, help="Scene to load, as a file path or engine path.")
    parser.add_argument("--out", required=True, help="Where the screenshot lands.")
    parser.add_argument("--render-tier", default="", metavar="NAME",
                        help="Render tier this run uses (a row in RenderProfile.cpp); "
                             "every tier is baked in, so this needs no rebuild")
    parser.add_argument("--render-api", choices=shot.RENDER_APIS, default=shot.RENDER_APIS[0],
                        help="Backend the run renders with. A baseline must have been taken on the same one; "
                             "the engine refuses a backend this build does not compile instead of falling back.")
    parser.add_argument("--pipeline", choices=shot.PIPELINES, default=None,
                        help="Render pipeline for the first frame; passed to the runtime as --pipeline. "
                             "Omitted keeps the backend's tier: opengl starts on forward, vulkan on deferred.")
    parser.add_argument("--width", type=int, help="Window width; the shot's own size may not match it.")
    parser.add_argument("--height", type=int, help="Window height; the shot's own size may not match it.")
    parser.add_argument("--frame", type=int, default=60,
                        help="Frames to run after the scene settles, then capture. The count starts at the"
                             " tick the scene becomes settled (assets resolved, no decode in flight), so"
                             " loading time cannot change what the frame shows.")
    parser.add_argument("--settle", type=int, default=10, help="Frames to keep running after the shot.")
    parser.add_argument("--fixed-dt", type=float, default=shot.DEFAULT_FIXED_DT,
                        help="Tick delta the runtime advances by, in seconds. A pinned frame number only"
                             " pins the image if the time it renders is pinned too; 0 keeps the wall clock"
                             " and makes two runs incomparable.")
    parser.add_argument("--baseline", help="Screenshot to diff the new one against.")
    parser.add_argument("--max-ratio", type=float, help="Fail when more than this share of pixels differs.")
    parser.add_argument("--heatmap", help="Write the delta against the baseline as a grayscale PNG here.")
    parser.add_argument("--json", action="store_true", help="Print the comparison as one JSON document.")
    parser.add_argument("--strict-logs", action="store_true",
                        help="Fail when a log line repeats more than --log-repeat-threshold times in this run.")
    parser.add_argument("--log-repeat-threshold", type=int, default=shot.REPEAT_THRESHOLD,
                        help="How often one normalised line may repeat before it counts as a loop.")


def shot_run(args: argparse.Namespace) -> None:
    project = xmake.require_project(args.project, args.command)
    apply_build_flags(args)
    with lease.held("shot " + (project.stem if project else "host")):
        xmake.build_targets(xmake.build_targets_for(project, False), args.build_arg)
    recipe = shot.Recipe(project=project, scene=Path(args.scene).expanduser(), output=Path(args.out).expanduser(),
                         pipeline=shot.pipeline_for(args.render_api, args.pipeline), width=args.width,
                         height=args.height, frame=args.frame,
                         settle=args.settle, render_api=args.render_api, fixed_dt=args.fixed_dt,
                         render_tier=args.render_tier, pipeline_explicit=args.pipeline is not None)
    run_output: list[str] = []

    def run_and_keep(engine_args: list[str]):
        result = xmake.run_runtime(project, False, [], engine_args, capture=True)
        run_output.append((getattr(result, "stdout", "") or "") + (getattr(result, "stderr", "") or ""))
        sys.stdout.write(run_output[-1])
        return result

    image = shot.take(recipe, run_and_keep)
    shot.report(recipe, image)
    offenders = shot.report_log(run_output[-1] if run_output else "", args.log_repeat_threshold)
    if args.strict_logs and offenders:
        raise SystemExit("shot: --strict-logs: the run repeated a log line past the threshold")
    if args.baseline:
        raise SystemExit(shot.compare(recipe, image, Path(args.baseline).expanduser(), args.max_ratio,
                                      Path(args.heatmap).expanduser() if args.heatmap else None, args.json))


def image_diff_args(parser: argparse.ArgumentParser) -> None:
    parser.add_argument("left", nargs="?", help="The reference PNG.")
    parser.add_argument("right", nargs="?", help="The PNG to compare against it.")
    parser.add_argument("--threshold", type=float, default=1.0,
                        help="Luminance delta below which a pixel counts as unchanged (default 1.0).")
    parser.add_argument("--max-ratio", type=float, help="Fail when more than this share of pixels changed.")
    parser.add_argument("--max-delta", type=float, help="Fail when any pixel differs by more than this delta.")
    parser.add_argument("--heatmap", help="Write the delta as a grayscale PNG here.")
    parser.add_argument("--json", action="store_true", help="Print one JSON document.")
    parser.add_argument("--self-test", action="store_true",
                        help="Check the reader and the diff against known-good and known-bad images.")


def image_diff_run(args: argparse.Namespace) -> None:
    if args.self_test:
        image_diff.self_test()
        return
    if not args.left or not args.right:
        fail("image-diff", "two images are required unless --self-test is given")
    raise SystemExit(image_diff.compare_paths(args.left, args.right, threshold=args.threshold,
                                              max_ratio=args.max_ratio, max_delta=args.max_delta,
                                              heatmap=args.heatmap, as_json=args.json))


def log_args(parser: argparse.ArgumentParser) -> None:
    parser.add_argument("path", nargs="?", help="A log file; defaults to the newest under Engine/Saved/Logs.")
    parser.add_argument("--noise", action="store_true", help="Also show known-benign signatures.")
    parser.add_argument("--json", action="store_true", help="Print one JSON document.")
    parser.add_argument("--fail-on", choices=("fatal", "warn", "never"), default="never",
                        help="Exit 1 when the run reached this level (default: never).")


def log_run(args: argparse.Namespace) -> None:
    raise SystemExit(logscan.main([
        *([args.path] if args.path else []),
        *(["--noise"] if args.noise else []),
        *(["--json"] if args.json else []),
        "--fail-on", args.fail_on,
    ]))


def sequence_args(parser: argparse.ArgumentParser) -> None:
    add_common_build_flags(parser)
    parser.add_argument("verb", choices=("record", "check"),
                        help="record a sequence, or prove it repeats.")
    parser.add_argument("rest", nargs=argparse.REMAINDER,
                        help="Flags forwarded to the sequence verb.")


def sequence_run(args: argparse.Namespace) -> None:
    from ya_tools import capture

    apply_build_flags(args)
    argv = [args.verb, *args.rest]
    project = xmake.require_project(args.project or "HelloMaterial", args.command)

    with lease.held("sequence " + (project.stem if project else "host")):
        exit_code = capture.main(
            argv,
            run=lambda engine_args: xmake.run_runtime(project, False, [], engine_args),
            project=project,
        )
    raise SystemExit(exit_code)


def shadow_args(parser: argparse.ArgumentParser) -> None:
    add_common_build_flags(parser)
    parser.add_argument("verb", choices=("analyse", "ab", "baselines", "trace"),
                        help="measure the frames of one recording, or compare two recordings of one sequence.")
    parser.add_argument("rest", nargs=argparse.REMAINDER,
                        help="Flags forwarded to the shadow verb.")


def shadow_run(args: argparse.Namespace) -> None:
    from ya_tools.diagnostics import shadow

    apply_build_flags(args)
    raise SystemExit(shadow.main([args.verb, *args.rest]))

def test_args(parser: argparse.ArgumentParser) -> None:
    parser.add_argument("--target", default="ya", help="Base test target name, e.g. ya -> ya-testing.")
    parser.add_argument("--filter", help="GoogleTest filter.")
    parser.add_argument("--force", action="store_true", help="Clean before build.")
    parser.add_argument("--build-arg", action="append", default=[], help="Extra argument forwarded to the build.")
    # Script regressions are not GoogleTest targets, and pretending they are is how they went
    # uncovered. They are named suites with stated prerequisites: two flags, no new framework.
    parser.add_argument("--suite", metavar="SUITE",
                        help="Run a script suite instead of a test target: scripts, scripts/<check>, or rpg.")
    parser.add_argument("--list-suites", dest="list_suites", action="store_true",
                        help="Print every script suite with what it needs, what it builds and what success means.")
    add_owner_flags(parser)


def test(args: argparse.Namespace) -> None:
    if args.list_suites:
        raise SystemExit(testing.describe())
    if args.suite:
        # A suite can call back into ./ya (which is a different process, so the in-process claim
        # request would not reach it): claim first, then the child sees the owner record.
        if args.claim_owner:
            lease.claim_owner(command="test --suite")
        raise SystemExit(testing.run(args.suite))
    target = f"{args.target}-testing"
    with lease.held("test " + target):
        if args.force:
            xmake.run(["xmake", "c"])
            lease.note_configure()
        service.build([*args.build_arg, target])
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
        ("b", "ya-shader-glslgen-test"),
        ("b", "ya-gui-workbench-workspace-test"),
        ("r", "ya-testing"),
        ("r", "ya-shader-glslgen-test"),
        # Every tracked scene / UI / tileset document must load without a dead field. It runs HERE, not in the
        # build-free gates cell, because it judges with the reflection registry compiled into ya-testing: without
        # that binary the honest answer is "environment not ready", which is not what a pre-build gate should
        # say on a checkout that simply has not built yet.
        ("script", "ya_tools/checks/check_asset_fields.py"),
        ("r", "ya-resource-runtime-closure-test"),
        ("r", "ya-rhi-vulkan-smoke"),
        ("r", "ya-gui-widgets-test"),
        ("r", "ya-gui-workbench-workspace-test"),
        ("script", "ya_tools/checks/ya_module_lint.py"),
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
        ("script", "../Engine/Test/Integration/gui/gui_workbench_gate.py", "--skip-build", "--skip-gpu"),
    ),
    "gui-monolith": (
        ("f", "-c", "-m", "debug", "--ya_profile=gui", "--ya_linkage=monolith", "-y"),
        ("f", "-m", "debug", "--ya_profile=gui", "--ya_linkage=monolith", "-y"),
        ("b", "-r", "ya-gui-minimal-host"),
        ("b", "-r", "GUIWorkbench"),
    ),
    "runtime-smoke": (
        ("f", "-c", "-m", "debug", "--ya_profile=engine", "--ya_linkage=shared", "--ya_target_type=editor", "-y"),
        ("f", "-m", "debug", "--ya_profile=engine", "--ya_linkage=shared", "--ya_target_type=editor", "-y"),
        ("script", "../Engine/Test/Integration/capability_gate.py", "--mode", "debug", "--backend", "all", "--strict"),
    ),
}


def _ci_asset_lock() -> None:
    """AP-02's other half: the derived-asset lock must match the disk.

    Runs only when this tree has cooked assets -- the lock IS the statement "these sources were
    baked and here is what came out", so a tree without one has nothing to check and no reason to
    fail. A separate step from the check table on purpose: a stale Derived/ is a content problem,
    and it should say so before the first compile.
    """
    lock = WORKSPACE_ROOT / "Assets.lock.json"
    if not lock.is_file():
        print("[ci] asset lock: none (no cooked assets in this tree)")
        return
    # probe, not run: the exit code is judged here so a stale payload is reported in the tool's own
    # words, under [ci], instead of being printed raw in the middle of the matrix.
    result = xmake.probe([str(WORKSPACE_ROOT / "ya"), "asset", "verify"])
    for line in (result.stdout + result.stderr).strip().splitlines():
        print("[ci] " + line)
    if result.returncode != 0:
        raise SystemExit("asset lock does not match the disk: Derived/ is stale, re-cook the sources")


def ci_args(parser: argparse.ArgumentParser) -> None:
    parser.add_argument(
        "--group", default="all", choices=[*CI_CELLS, "gates", "all"],
        help="Matrix cell to run; gates runs only the build-free checks; all runs both.",
    )


def ci(args: argparse.Namespace) -> None:
    # The commit gate goes first: it installs the hook if this clone never had one, then audits the
    # commits this branch would add. Everything after it comes from the shared table of build-free
    # checks (Script/ya_tools/checks.py) -- the SAME rows ./ya lint runs. They were two hand-kept
    # lists until that table existed, which is how a check could end up in one and not the other.
    _ci_commit_gate()
    if args.group in ("all", "gates"):
        _ci_asset_lock()
        status = checks.run()
        if status:
            raise SystemExit(status)
    for name, steps in CI_CELLS.items():
        if args.group not in ("all", name):
            continue
        print(f"== {name.replace('-', ' + ')} ==")
        for step in steps:
            if step[0] == "script":
                _ci_script(*step[1:])
            elif step[0] == "f":
                # A configure step is a transaction in its own right: it writes the state every
                # later step of this cell reads.
                with lease.held("ci configure"):
                    xmake.run(["xmake", *step])
                    lease.note_configure()
                service.publish_debug_env()
            elif step[0] == "b":
                code = service.build([*step[1:]])
                if code != 0:
                    raise SystemExit(code)
            elif step[0] == "r":
                with lease.held("ci run " + step[1]):
                    xmake.run(["xmake", *step])
            else:
                xmake.run(["xmake", *step])
    print("CI matrix OK")


def lint_args(parser: argparse.ArgumentParser) -> None:
    parser.add_argument("--list", action="store_true",
                        help="Print every check, what it needs and what its failure means.")
    parser.add_argument("--only", action="append", default=[], metavar="NAME",
                        help="Run one check by name (repeatable); --list shows the names.")
    parser.add_argument("--stage", choices=("static", "all"), default="static",
                        help="static: tree and freshness rules, the ones a working session can afford"
                             " (default). all: also the tooling's own suites, which ./ya ci runs.")
    parser.add_argument("-q", "--quiet", action="store_true",
                        help="print only the rows that need a reader, and the summary")
    parser.add_argument("--verbose", action="store_true",
                        help="print every row and every command; undoes --quiet and the gate default")
    parser.add_argument("--gate", action="store_true",
                        help="Judge only what this tree made worse: new reds block, KNOWN_RED entries"
                             " pass until they expire or go green. The pre-commit hook runs this.")
    parser.add_argument("--jobs", type=int, default=None, metavar="N",
                        help="Parallel checks (default: min(8, cpu count)); 1 runs them in order.")


def lint(args: argparse.Namespace) -> None:
    # Same rows, same runner as the gates phase of ./ya ci: this command exists so that checking
    # a tree before a commit does not mean remembering a list of script names.
    raise SystemExit(checks.run(args.only or None, list_only=args.list,
                                stage=getattr(args, "stage", "static"),
                                jobs=getattr(args, "jobs", None),
                                gate=getattr(args, "gate", False),
                                quiet=False if getattr(args, "verbose", False)
                                else (True if (getattr(args, "gate", False)
                                               or getattr(args, "quiet", False)) else None)))


def verify_args(parser: argparse.ArgumentParser) -> None:
    parser.add_argument(
        "--skip", action="append", default=[], choices=("lint", "test"),
        help="Phase to leave out (repeatable). Default runs every phase.",
    )
    parser.add_argument(
        "--filter", default="",
        help="GoogleTest filter for the test phase; a filtered run is not a full verification.",
    )


def verify(args: argparse.Namespace) -> None:
    """Every gate this checkout can run, in one command, judged as one result.

    Each phase already exists on its own (`./ya lint`, `./ya test`); this is the composition,
    not a second implementation. A phase runs to completion even when an earlier one is red,
    because a reader wants the whole list of what is broken, not the first item.

    The exit code is 0 only when every phase passed. A skipped phase is reported as skipped
    and never counts as a pass.
    """
    phases = []

    if "lint" not in args.skip:
        print("== lint ==", flush=True)
        # stage=all, not the session default: the tooling's own suites are part of what
        # verification means, and they are what catches a check going stale.
        phases.append(("lint", checks.run(stage="all", jobs=None, quiet=True)))

    if "test" not in args.skip:
        print("== test ==", flush=True)
        phases.append(("test", _verify_run_tests(args.filter)))

    print("\n== summary ==", flush=True)
    failed = [name for name, code in phases if code != 0]
    for name, code in phases:
        verdict = "PASS" if code == 0 else "FAIL"
        print("[verify] " + name.ljust(8) + verdict)
    for name in args.skip:
        print("[verify] " + name.ljust(8) + "SKIPPED")
    if failed:
        raise SystemExit("[verify] FAIL: " + ", ".join(failed))
    if not phases:
        # Skipping every phase is not a verification. Saying PASS here would make
        # "--skip lint --skip test" the cheapest way to a green check.
        raise SystemExit("[verify] nothing ran: every phase was skipped")
    print("[verify] PASS: " + str(len(phases)) + " phase(s), nothing left to act on")


def _verify_run_tests(test_filter: str) -> int:
    """Build and run the whole GoogleTest target.

    Delegated to `ya test` so the build, checkout lease and temporary directory come from the
    same code path a developer uses; a verification that ran the binary by hand could pass on
    a stale build and nobody would see it.
    """
    command = [sys.executable, "-m", "ya_cli", "test", "--target", "ya"]
    if test_filter:
        command += ["--filter", test_filter]
    result = launch.run(command, cwd=str(WORKSPACE_ROOT), check=False)
    return result.returncode


def _ci_script(script: str, *args: str) -> None:
    if script.startswith("ya_tools/"):
        xmake.run([sys.executable, "-m", script.removesuffix(".py").replace("/", "."), *args])
    else:
        xmake.run([sys.executable, str(SCRIPT_DIR / script), *args])


def _ci_commit_gate() -> None:
    # The hook lives in the git dir, which no clone carries, so "someone remembered to install it"
    # cannot be the guarantee. Two things close that: install it here (idempotent, a second), and
    # audit main..HEAD -- the commits this branch would add -- so a hook-less clone or a
    # --no-verify commit still fails before it lands.
    # A missing required gate is a failure; the package comes from explicit setup.
    launch.run([sys.executable, "-m", "ya_tools.environment.install_git_hooks"],
                   cwd=WORKSPACE_ROOT, check=True)
    branch = launch.probe(
        ["git", "rev-parse", "--abbrev-ref", "HEAD"], cwd=WORKSPACE_ROOT, capture_output=True, text=True, check=False
    ).stdout.strip()
    if branch in ("", "HEAD", "main"):
        return  # nothing of our own to audit on the trunk
    xmake.run([sys.executable, "-m", "ya_tools.checks.ya_agent_commit_gate", "--range", "main..HEAD"])


def cache_args(parser: argparse.ArgumentParser) -> None:
    parser.add_argument(
        "action",
        nargs="?",
        default="status",
        choices=["status", "trim", "clean"],
        help="status (default): where this checkout's object cache is and how big it grew; "
        "trim: delete the oldest objects until it fits the budget; clean: delete it entirely.",
    )
    parser.add_argument("--budget", default="", metavar="SIZE",
                        help="Budget for this run (e.g. 10G). Default: YA_CACHE_BUDGET, else the built-in one.")
    parser.add_argument("--dry-run", dest="dry_run", action="store_true",
                        help="Report what trim would delete, delete nothing.")


def cache_cmd(args: argparse.Namespace) -> None:
    try:
        budget = object_cache.parse_budget(args.budget) if args.budget else object_cache.budget_bytes()
    except ValueError as error:
        fail("cache", str(error))
        return
    root = object_cache.cache_dir(WORKSPACE_ROOT)
    if args.action == "status":
        print(object_cache.status_text(WORKSPACE_ROOT))
        return
    if args.action == "clean":
        held = object_cache.clear(root)
        print(f"removed {object_cache.human(held)} from {root}; the next build recompiles")
        return
    before, count = object_cache.measure(root)
    if before <= budget:
        print(f"{object_cache.human(before)} in {count} objects: within budget "
              f"{object_cache.human(budget)}")
        return
    result = object_cache.trim(root, budget, dry_run=args.dry_run)
    verb = "would remove" if args.dry_run else "removed"
    print(f"{verb} {result.deleted}/{count} objects ({object_cache.human(result.freed)}): "
          f"{object_cache.human(before)} -> {object_cache.human(result.kept)} "
          f"(budget {object_cache.human(budget)})")
    if result.kept > budget:
        print(f"{result.fresh_skipped} object(s) newer than "
              f"{object_cache.FRESH_SECONDS // 60} min were kept; trim again later")


def vulkan_sdk_args(parser: argparse.ArgumentParser) -> None:
    parser.add_argument("--version", help="Requested Vulkan SDK version.")
    parser.add_argument("--force", action="store_true", help="Reinstall even if already present.")


def vulkan_sdk(args: argparse.Namespace) -> None:
    module = xmake.VULKAN_SDK_MODULES.get(sys.platform)
    if module is None:
        raise SystemExit(
            f"No Vulkan SDK installer for {sys.platform}. Install the LunarG SDK from"
            " https://vulkan.lunarg.com/sdk/home and set VULKAN_SDK."
        )
    cmd = [sys.executable, "-m", module]
    cmd += ["--version", args.version] if args.version else ["--latest"]
    if args.force:
        cmd.append("--force")
    xmake.run(cmd)
    # Installing an SDK is exactly the event that used to leave the debugger pointing at the
    # previous version; publish the environment while the answer is known.
    service.publish_debug_env()


def help_args(parser: argparse.ArgumentParser) -> None:
    parser.add_argument("--all", action="store_true", help="Also print the full help of every command.")


def show_help(args: argparse.Namespace) -> None:
    # Imported here on purpose: `cli` is assembled from this module's table.
    from .cli import build_parser

    build_parser().print_help()
    if args.all:
        for command in command_table():
            print(SUBCOMMAND_PARSERS[command.name].format_help())
