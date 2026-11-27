"""`./ya control`: the human adapter over the shared control service.

Instance discovery, port allocation, the RPC client and the whole start/attach/stop
lifecycle live in `ya_tools.control`. What stays here is argparse, the wording users
read, and the one thing only the launcher knows: how to build and where the current
configuration's binary is.

The engine-side contract is Core/Os/InstanceRegistry plus the automation control
server; nothing here reproduces its file-name hashing, and nothing here silently
falls back from a native automation method to a script command (or back).
"""

from __future__ import annotations

import argparse
import json
import os
import sys

from ya_tools.control import (
    DEFAULT_LIFETIME_S,
    DEFAULT_STARTUP_TIMEOUT_S,
    RpcError,
    attach,
    describe_many,
    select,
    start,
    stop_matching,
)

from . import SCRIPT_DIR, SUBCOMMAND_PARSERS, WORKSPACE_ROOT, CommandParser, fail, xmake

CONTROL_DESCRIPTION = (
    "Instance-lifecycle entry for automation. `start` reuses the live instance for a project instead "
    "of starting a second one, and every instance it starts carries a wall-clock ceiling, so a "
    "forgotten run ends by itself."
)


def _filter(args: argparse.Namespace) -> tuple:
    """The project/mode pair the instance filters use."""
    project = xmake.resolve_project(args.project, "control") if args.project else None
    mode = "game" if args.game else ("editor" if args.editor else None)
    return project, mode


def _attach(args: argparse.Namespace):
    project, mode = _filter(args)
    if project is None:
        fail("control", "control call needs --project to pick the instance to talk to.")
    try:
        return attach(project, mode or "editor")
    # Both SessionError and the build package's TargetQueryError are RuntimeErrors:
    # an unresolvable launch is the caller's answer, not a traceback.
    except RuntimeError as exc:
        raise SystemExit(str(exc))


def control_status(args: argparse.Namespace) -> None:
    project, mode = _filter(args)
    live, stale = select(project, mode)
    checkout = WORKSPACE_ROOT
    if getattr(args, "json", False):
        print(json.dumps([instance.as_json(checkout) for instance in live], indent=2))
        return
    if live:
        print("live engine instances:")
        for line in describe_many(live, checkout):
            print(line)
    else:
        print("no live engine instances")
    if stale:
        print(f"(dropped {stale} record(s) of exited processes)")


def _refuse_stale_artifacts(mode: str) -> None:
    """Refuse to launch a target whose files no longer match the build that signed them.

    Without --build this command reuses whatever is on disk. When that differs from the
    recorded proof the process is not the binary this tree describes, and the failure it
    produces is a crash in an unrelated function (moved class layouts and vtables), which
    reads as a source bug instead of as a stale file.
    """
    target = "ya-game-editor" if mode == "editor" else "ya-runtime"
    try:
        mismatched = xmake.artifacts_outside_proof(target)
    # A checkout that cannot answer is not evidence of a stale artifact: the launch itself
    # reports an unresolvable target, and guessing here would turn that into a second error.
    except RuntimeError:
        return
    if not mismatched:
        return
    listed = ", ".join(name for name, _ in mismatched[:5])
    raise SystemExit(
        f"control: {target} is out of date with this build ({listed}); it would run a "
        f"binary that does not match the rest of the tree.\n"
        f"  Rebuild it first: ./ya control start --build"
    )


def control_start(args: argparse.Namespace) -> None:
    project = xmake.require_project(args.project, "control")
    mode = "game" if args.game else "editor"

    if args.build:
        xmake.build_targets(xmake.build_targets_for(project, mode == "editor"), args.build_arg)
    else:
        _refuse_stale_artifacts(mode)

    try:
        # No launch argument: the shared entry resolves this checkout's engine inside the
        # build package's reading lease, so the CLI cannot forget to take it.
        session = start(
            project,
            mode,
            lifetime=args.lifetime if args.lifetime is not None else DEFAULT_LIFETIME_S,
            startup_timeout=float(args.startup_timeout),
            port=args.port,
            focus=args.focus,
            engine_args=tuple(args.engine_arg),
        )
    # Both SessionError and the build package's TargetQueryError are RuntimeErrors:
    # an unresolvable launch is the caller's answer, not a traceback.
    except RuntimeError as exc:
        raise SystemExit(str(exc))

    for note in session.notes:
        print(note)

    if args.json:
        print(json.dumps({
            "pid": session.pid,
            "mode": session.mode,
            "project": session.project,
            "controlPort": session.port,
            "owned": session.owned,
            "alreadyRunning": not session.owned,
            "log": str(session.log_path) if session.log_path else None,
            "lifetime": args.lifetime if args.lifetime is not None else DEFAULT_LIFETIME_S,
        }, indent=2))
        return

    print(f"running: pid {session.pid} ({session.mode}) for {session.project}")
    if session.owned:
        print(f"  lifetime ceiling {(args.lifetime if args.lifetime is not None else DEFAULT_LIFETIME_S):.0f}s (0 = unlimited)")
        print(f"  log {session.log_path}")
    print(f"  control port {session.port}")
    print(f"  call: ./ya control call --project {args.project} <script.command> '{{\"k\":\"v\"}}'")
    print(f"  method: ./ya control call --method --project {args.project} <automation_method> '{{\"k\":\"v\"}}'")
    print(f"  mcp:  ./ya control mcp --project {args.project}")


def control_stop(args: argparse.Namespace) -> None:
    project, mode = _filter(args)
    if project is None and not args.all:
        fail("control", "control stop needs --project, or --all to stop every live instance.")
    try:
        report = stop_matching(project, mode, all_instances=args.all)
    # Both SessionError and the build package's TargetQueryError are RuntimeErrors:
    # an unresolvable launch is the caller's answer, not a traceback.
    except RuntimeError as exc:
        raise SystemExit(str(exc))
    for note in report.notes:
        print(note)
    if not report.all_stopped:
        # An instance survived every level we have. Report it by what the call returned:
        # the wording of a note is free to change, a returned failure is not.
        raise SystemExit(1)


def control_call(args: argparse.Namespace) -> None:
    session = _attach(args)
    params = json.loads(args.params) if args.params else {}
    if not isinstance(params, dict):
        raise SystemExit("control call: parameters must be a JSON object")
    try:
        if args.raw_method:
            result = session.call(args.method, params)
        else:
            result = session.command(args.method, params)
    except RpcError as exc:
        print(f"error: {exc}", file=sys.stderr)
        raise SystemExit(1)
    print(json.dumps(result, ensure_ascii=False, indent=2))


def control_mcp(args: argparse.Namespace) -> None:
    session = _attach(args)
    # exec, not spawn: the bridge must not leave a wrapper process behind for the
    # whole session. exec replaces this process with no trace of its own, so the
    # announced line is the only record that it happened.
    argv = [sys.executable, "-m", "ya_tools.control.mcp", "--port", str(session.port)]
    xmake.announce(argv)
    os.execv(sys.executable, argv)


def show_control_help(args: argparse.Namespace) -> None:
    SUBCOMMAND_PARSERS["control"].print_help()


def _target_flags(parser: argparse.ArgumentParser) -> None:
    """The instance selector every `control` subcommand accepts."""
    parser.add_argument("--project", help="Project name, or path to a .yaproject file.")
    parser.add_argument("--editor", action="store_true", help="Editor instance.")
    parser.add_argument(
        "--focus",
        action="store_true",
        help="Let the instance take desktop focus and be placed normally (default: not focusable, peeking at a corner).",
    )
    parser.add_argument("--game", action="store_true", help="Game instance.")


def control_args(parser: argparse.ArgumentParser) -> None:
    parser.description = CONTROL_DESCRIPTION
    subparsers = parser.add_subparsers(dest="control_command", parser_class=CommandParser)

    status = subparsers.add_parser("status", help="List live instances (and drop records of exited ones).")
    _target_flags(status)
    status.add_argument(
        "--json",
        action="store_true",
        help="Machine-readable list: pid, mode, project, controlPort and whether it belongs to this checkout.",
    )
    status.set_defaults(func=control_status)

    start_parser = subparsers.add_parser(
        "start", help="Attach to the live instance for a project, or start exactly one with a lifetime ceiling."
    )
    _target_flags(start_parser)
    start_parser.add_argument("--port", type=int, help="Automation control port; default picks a free one.")
    start_parser.add_argument(
        "--lifetime",
        type=float,
        help=f"Wall-clock ceiling in seconds (default {DEFAULT_LIFETIME_S:.0f}); 0 disables it.",
    )
    start_parser.add_argument(
        "--startup-timeout",
        type=float,
        default=float(DEFAULT_STARTUP_TIMEOUT_S),
        help="Seconds to wait for the instance to publish itself and accept automation calls.",
    )
    start_parser.add_argument("--build", action="store_true", help="Build before starting.")
    start_parser.add_argument("--build-arg", action="append", default=[], help="Extra argument forwarded to `xmake b`.")
    start_parser.add_argument("--engine-arg", action="append", default=[], help="Extra argument forwarded to ya-runtime.")
    start_parser.add_argument(
        "--json",
        action="store_true",
        help="Machine-readable result: pid, mode, project, controlPort, owned, alreadyRunning, log.",
    )
    start_parser.set_defaults(func=control_start)

    stop = subparsers.add_parser("stop", help="Quit the matching instance(s), escalating if needed.")
    _target_flags(stop)
    stop.add_argument("--all", action="store_true", help="Stop every live instance, not just one project's.")
    stop.set_defaults(func=control_stop)

    call = subparsers.add_parser("call", help="Call one automation method on the live instance.")
    _target_flags(call)
    call.add_argument("method", help="A registered script command, e.g. game.ui.query; with --method, an automation method.")
    call.add_argument("params", nargs="?", default="{}", help="JSON object of arguments.")
    call.add_argument(
        "--method",
        dest="raw_method",
        action="store_true",
        help="Treat METHOD as an automation method (capture_screenshot, set_editor_camera, quit, ...) "
        "instead of a registered script command. Parameters, the result value and errors pass through unchanged.",
    )
    call.set_defaults(func=control_call)

    mcp = subparsers.add_parser("mcp", help="Serve MCP on stdin/stdout for the live instance.")
    _target_flags(mcp)
    mcp.set_defaults(func=control_mcp)
