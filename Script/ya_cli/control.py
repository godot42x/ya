"""`./ya control`: drive a live engine instance.

The engine publishes an instance record and serves automation RPC on a port; this
module reads those records, starts at most one instance per project, and talks to it.
The engine-side contract is Core/Os/InstanceRegistry, and the client never reproduces
its file-name hashing because the record carries its own key.
"""

from __future__ import annotations

import argparse
import json
import os
import re
import signal
import socket
import subprocess
import sys
import tempfile
import time
from pathlib import Path

from . import SCRIPT_DIR, SUBCOMMAND_PARSERS, WORKSPACE_ROOT, CommandParser, fail, xmake

INSTANCE_DIR = Path(tempfile.gettempdir()) / "ya-instances"
ANSI_ESCAPE_RE = re.compile(r"\x1b\[[0-9;]*[A-Za-z]")

# A control instance is started by tooling, so it is bounded by default: an agent
# that forgets one must not leave it holding the GPU, the port and the build outputs
# forever. --lifetime 0 is the explicit opt-out, not the default.
DEFAULT_LIFETIME_S = 1800
DEFAULT_STARTUP_TIMEOUT_S = 120
STOP_GRACE_S = 10
STOP_KILL_GRACE_S = 5

CONTROL_DESCRIPTION = (
    "Instance-lifecycle entry for automation. `start` reuses the live instance for a project instead "
    "of starting a second one, and every instance it starts carries a wall-clock ceiling, so a "
    "forgotten run ends by itself."
)


def read_instance_records() -> list[dict[str, str]]:
    """Every published instance record; a record without a pid or key is not one."""
    records: list[dict[str, str]] = []
    for path in sorted(INSTANCE_DIR.glob("*.instance.json")):
        try:
            lines = path.read_text(encoding="utf-8", errors="replace").splitlines()
        except OSError:
            continue
        fields = {name: value for name, separator, value in (line.partition("=") for line in lines) if separator}
        if fields.get("pid") and fields.get("key"):
            records.append(fields | {"recordPath": str(path)})
    return records


def is_process_alive(pid: int) -> bool:
    if pid <= 0:
        return False
    try:
        os.kill(pid, 0)
    except ProcessLookupError:
        return False
    except OSError as exc:  # EPERM: it exists, but belongs to someone else.
        return isinstance(exc, PermissionError)
    return True


def select_instances(project: Path | None = None, mode: str | None = None) -> tuple[list[dict[str, str]], int]:
    """Live instances matching the filters, plus how many stale records were dropped."""
    live: list[dict[str, str]] = []
    stale = 0
    for record in read_instance_records():
        if not is_process_alive(int(record["pid"])):
            stale += 1
            try:
                os.unlink(record["recordPath"])
            except OSError:
                pass
            continue
        if project is not None and record.get("project") != str(project):
            continue
        if mode is not None and record.get("mode") != mode:
            continue
        live.append(record)
    live.sort(key=lambda record: int(record.get("startedAtUnixMs", "0")))
    return live, stale


def describe_instance(record: dict[str, str]) -> str:
    port = record.get("controlPort", "0")
    started = int(record.get("startedAtUnixMs", "0")) // 1000
    uptime = max(0, int(time.time()) - started) if started else 0
    reachable = f"control port {port}" if port != "0" else "no control port (not drivable)"
    project = record.get("project") or "<no project>"
    return f"pid {record['pid']:<7} {record.get('mode', '?'):<6} {uptime:>5}s  {reachable:<34} {project}"


def rpc(port: int, method: str, params: dict | None = None, timeout: float = 10.0) -> dict:
    with socket.create_connection(("127.0.0.1", port), timeout=timeout) as sock:
        sock.sendall((json.dumps({"method": method, "id": 1, "params": params or {}}) + "\n").encode("utf-8"))
        data = b""
        while b"\n" not in data:
            chunk = sock.recv(65536)
            if not chunk:
                raise RuntimeError("engine closed the automation connection")
            data += chunk
    response = json.loads(data.decode("utf-8"))
    if not response.get("ok"):
        raise RuntimeError(response.get("error", "engine rpc failed"))
    return response.get("result", {})


def free_tcp_port() -> int:
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as sock:
        sock.bind(("127.0.0.1", 0))
        return int(sock.getsockname()[1])


def runtime_binary_path() -> Path:
    result = subprocess.run(
        ["xmake", "show", "-t", "ya-runtime"], cwd=WORKSPACE_ROOT, check=True, text=True, capture_output=True
    )
    match = re.search(r"targetfile:\s+([^\n]+)", ANSI_ESCAPE_RE.sub("", result.stdout))
    if not match:
        raise RuntimeError("cannot resolve the ya-runtime binary path from `xmake show -t ya-runtime`")
    binary = (WORKSPACE_ROOT / match.group(1).strip()).resolve()
    if not binary.is_file():
        raise RuntimeError(f"ya-runtime is not built at {binary}; run `./ya build --editor` first")
    return binary


def tail_file(path: Path, lines: int) -> str:
    try:
        return "\n".join(path.read_text(encoding="utf-8", errors="replace").splitlines()[-lines:])
    except OSError:
        return ""


def wait_for_instance(pid: int, timeout_s: float, log_path: Path) -> dict[str, str]:
    """Wait for pid's own record; we know the pid, so readiness is exact rather than
    a port probe that could reach a different process."""
    deadline = time.time() + timeout_s
    while time.time() < deadline:
        for record in read_instance_records():
            if int(record["pid"]) == pid:
                return record
        if not is_process_alive(pid):
            print(tail_file(log_path, 25), file=sys.stderr)
            raise SystemExit(f"engine exited during startup; log: {log_path}")
        time.sleep(0.25)
    print(tail_file(log_path, 25), file=sys.stderr)
    raise SystemExit(f"engine did not become ready within {timeout_s:.0f}s; log: {log_path}")


def terminate(pid: int, sig: int) -> None:
    try:
        os.kill(pid, sig)
    except (ProcessLookupError, PermissionError):
        pass


def wait_for_exit(pid: int, timeout_s: float) -> bool:
    deadline = time.time() + timeout_s
    while time.time() < deadline:
        if not is_process_alive(pid):
            return True
        time.sleep(0.2)
    return not is_process_alive(pid)


def bridge_command(record: dict[str, str], extra: list[str]) -> list[str]:
    return [sys.executable, str(SCRIPT_DIR / "ya_mcp_bridge.py"), "--port", record["controlPort"], *extra]


def control_filter(args: argparse.Namespace) -> tuple[Path | None, str | None]:
    project = xmake.resolve_project(args.project, "control") if args.project else None
    mode = "game" if args.game else ("editor" if args.editor else None)
    return project, mode


def control_attach(project: Path, mode: str | None) -> dict[str, str]:
    live, _ = select_instances(project, mode)
    drivable = [record for record in live if record.get("controlPort", "0") != "0"]
    if drivable:
        return drivable[0]
    if live:
        fail(
            "control",
            f"instance pid {live[0]['pid']} is running for {project} but serves no automation control "
            f"port, so it cannot be driven.\nrestart it under control:\n"
            f"  ./ya control stop --project {project}\n"
            f"  ./ya control start --project {project}",
        )
    fail(
        "control",
        f"no live instance for {project} ({mode or 'editor'}). start one first:\n"
        f"  ./ya control start --project {project}",
    )


def control_status(args: argparse.Namespace) -> None:
    project, mode = control_filter(args)
    live, stale = select_instances(project, mode)
    if live:
        print("live engine instances:")
        for record in live:
            print(f"  {describe_instance(record)}")
    else:
        print("no live engine instances")
    if stale:
        print(f"(dropped {stale} record(s) of exited processes)")


def control_start(args: argparse.Namespace) -> None:
    project = xmake.require_project(args.project, "control")
    mode = "game" if args.game else "editor"

    live, stale = select_instances(project, mode)
    if live:
        # Attaching is the point: a second engine on one project is refused by the
        # kernel anyway, and the caller wants control, not another process.
        print(f"already running, attaching instead of starting another one (dropped {stale} stale record(s)):")
        print(f"  {describe_instance(live[0])}")
        return

    port = args.port if args.port else free_tcp_port()
    lifetime = args.lifetime if args.lifetime is not None else DEFAULT_LIFETIME_S
    log_path = WORKSPACE_ROOT / "Engine" / "Saved" / "Automation" / f"control-{mode}-{project.stem}-{port}.log"
    log_path.parent.mkdir(parents=True, exist_ok=True)

    if args.build:
        xmake.build_targets(xmake.build_targets_for(project, mode == "editor"), args.build_arg)

    cmd = [str(runtime_binary_path()), f"--ya-project={project}", f"--automation-control-port={port}"]
    cmd += ["--editor"] if mode == "editor" else []
    cmd += [f"--max-lifetime-seconds={lifetime}", *args.engine_arg]

    print("starting: " + " ".join(cmd))
    with open(log_path, "w", encoding="utf-8") as log_handle:
        engine = subprocess.Popen(
            cmd,
            cwd=WORKSPACE_ROOT,
            env=xmake.build_subprocess_env(),
            stdin=subprocess.DEVNULL,
            stdout=log_handle,
            stderr=subprocess.STDOUT,
            # Survives the shell / tool call that launched it, so one instance outlives
            # the command that asked for it -- paired with the lifetime ceiling above,
            # which is what keeps that from being forever.
            start_new_session=True,
        )

    record = wait_for_instance(engine.pid, float(args.startup_timeout), log_path)
    port = record.get("controlPort", "0")
    print(f"running: pid {record['pid']} ({record.get('mode')}) for {record.get('project')}")
    print(f"  lifetime ceiling {lifetime:.0f}s (0 = unlimited)")
    print(f"  log {log_path}")
    if port == "0":
        print("  no automation control port: this run cannot be driven (stop it with `control stop`)")
        return
    print(f"  control port {port}")
    print(f"  call: ./ya control call --project {args.project} <method> '{{\"k\":\"v\"}}'")
    print(f"  mcp:  ./ya control mcp --project {args.project}")
    print(f"  raw:  python3 {(SCRIPT_DIR / 'ya_mcp_bridge.py').relative_to(WORKSPACE_ROOT)} --port {port}")


def control_stop(args: argparse.Namespace) -> None:
    project, mode = control_filter(args)
    if project is None and not args.all:
        fail("control", "control stop needs --project, or --all to stop every live instance.")

    live, stale = select_instances(project, mode)
    if not live:
        print(f"nothing to stop (dropped {stale} record(s) of exited processes)")
        return

    failures = 0
    for record in live:
        pid = int(record["pid"])
        port = int(record.get("controlPort", "0"))
        print(f"stopping pid {pid} ({record.get('mode')}, {record.get('project')})")

        asked = False
        if port and is_process_alive(pid):
            try:
                rpc(port, "quit", timeout=5.0)
                asked = True
            except (OSError, RuntimeError, ValueError):
                pass
        if asked and wait_for_exit(pid, STOP_GRACE_S):
            print("  asked it to quit; exited cleanly")
            continue

        # A run that ignores (or never had) the control channel still has to end:
        # leaving it because the polite path failed is how strays accumulate.
        if is_process_alive(pid):
            terminate(pid, signal.SIGTERM)
        if wait_for_exit(pid, STOP_KILL_GRACE_S):
            print("  did not quit on request; terminated")
            continue
        if is_process_alive(pid):
            terminate(pid, signal.SIGKILL)
        if wait_for_exit(pid, STOP_KILL_GRACE_S):
            print("  ignored SIGTERM; killed")
            continue
        print(f"  still alive after SIGKILL; pid {pid} needs a manual look", file=sys.stderr)
        failures += 1

    for record in live:
        if not is_process_alive(int(record["pid"])):
            try:
                os.unlink(record["recordPath"])
            except OSError:
                pass
    if failures:
        raise SystemExit(1)


def control_call(args: argparse.Namespace) -> None:
    project, mode = control_filter(args)
    if project is None:
        fail("control", "control call needs --project to pick the instance to talk to.")
    extra = ["--call", args.method, args.params]
    if args.raw_method:
        extra.insert(0, "--raw")
    result = subprocess.run(
        bridge_command(control_attach(project, mode or "editor"), extra),
        cwd=WORKSPACE_ROOT,
        env=xmake.build_subprocess_env(),
    )
    if result.returncode != 0:
        # The remote call failed; the caller has to see that, not exit 0.
        raise SystemExit(result.returncode)


def control_mcp(args: argparse.Namespace) -> None:
    project, mode = control_filter(args)
    if project is None:
        fail("control", "control mcp needs --project to pick the instance to talk to.")
    # exec, not spawn: the bridge must not leave a wrapper process behind for the
    # whole session.
    os.execv(sys.executable, bridge_command(control_attach(project, mode or "editor"), []))


def show_control_help(args: argparse.Namespace) -> None:
    SUBCOMMAND_PARSERS["control"].print_help()


def _target_flags(parser: argparse.ArgumentParser) -> None:
    """The instance selector every `control` subcommand accepts."""
    parser.add_argument("--project", help="Project name, or path to a .yaproject file.")
    parser.add_argument("--editor", action="store_true", help="Editor instance.")
    parser.add_argument("--game", action="store_true", help="Game instance.")


def control_args(parser: argparse.ArgumentParser) -> None:
    parser.description = CONTROL_DESCRIPTION
    subparsers = parser.add_subparsers(dest="control_command", parser_class=CommandParser)

    status = subparsers.add_parser("status", help="List live instances (and drop records of exited ones).")
    _target_flags(status)
    status.set_defaults(func=control_status)

    start = subparsers.add_parser(
        "start", help="Attach to the live instance for a project, or start exactly one with a lifetime ceiling."
    )
    _target_flags(start)
    start.add_argument("--port", type=int, help="Automation control port; default picks a free one.")
    start.add_argument(
        "--lifetime",
        type=float,
        help=f"Wall-clock ceiling in seconds (default {DEFAULT_LIFETIME_S}); 0 disables it.",
    )
    start.add_argument(
        "--startup-timeout",
        type=float,
        default=float(DEFAULT_STARTUP_TIMEOUT_S),
        help="Seconds to wait for the instance to publish itself.",
    )
    start.add_argument("--build", action="store_true", help="Build before starting.")
    start.add_argument("--build-arg", action="append", default=[], help="Extra argument forwarded to `xmake b`.")
    start.add_argument("--engine-arg", action="append", default=[], help="Extra argument forwarded to ya-runtime.")
    start.set_defaults(func=control_start)

    stop = subparsers.add_parser("stop", help="Quit the matching instance(s), escalating if needed.")
    _target_flags(stop)
    stop.add_argument("--all", action="store_true", help="Stop every live instance, not just one project's.")
    stop.set_defaults(func=control_stop)

    call = subparsers.add_parser("call", help="Call one automation method on the live instance.")
    _target_flags(call)
    call.add_argument("method", help="Automation method, e.g. eval_js or a registered command name.")
    call.add_argument("params", nargs="?", default="{}", help="JSON object of arguments.")
    call.add_argument(
        "--method",
        dest="raw_method",
        action="store_true",
        help="Treat METHOD as an automation method (capture_screenshot, set_render_pipeline, ...) "
        "instead of a registered script command. Parameters and errors are passed through unchanged.",
    )
    call.set_defaults(func=control_call)

    mcp = subparsers.add_parser("mcp", help="Serve MCP on stdin/stdout for the live instance.")
    _target_flags(mcp)
    mcp.set_defaults(func=control_mcp)
