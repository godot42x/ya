"""Sessions: one engine instance, the client that drives it, and who owns its lifetime.

Drivers used to reimplement this per script -- build, Popen a launcher, probe a port,
kill the launcher -- and every copy got at least one part wrong: a port probe reaching
a different process, a launcher killed while its engine survived, "start success"
reported for an instance that serves no control port at all.

The rule this module encodes:

* readiness is the instance record for **our** pid (identity), not a reachable port;
* drivability is `controlPort > 0`, and an instance that is not drivable is a
  failure, never a success with a warning;
* ownership is decided where the instance came from. `owned=True` (we started it) is
  cleaned up by `close()`; `owned=False` (we attached) is left alone -- stopping
  somebody else's run under the name of "cleanup" is a worse bug than a stray.
"""

from __future__ import annotations

import os
import signal
import socket
import subprocess
import time
from contextlib import ExitStack
from dataclasses import dataclass
from pathlib import Path
from typing import Callable

from . import instances, ports
from .instances import MODE_EDITOR, Instance
from .launch import EngineLaunch, default_launch, launch_command, reading_lease
from .rpc import RpcClient, RpcError
from ya_tools import launch as process_launcher  # the one place this tooling records a child process

# A control instance is started by tooling, so it is bounded by default: an agent that
# forgets one must not leave it holding the GPU, the port and the build outputs forever.
# --lifetime 0 is the explicit opt-out, not the default.
DEFAULT_LIFETIME_S = 1800.0
DEFAULT_STARTUP_TIMEOUT_S = 120.0
STOP_GRACE_S = 10.0
STOP_KILL_GRACE_S = 5.0
READY_POLL_S = 0.25
LISTEN_POLL_S = 0.1
# An instance that is already up accepts now; anything longer is a boot, not an attach.
ATTACH_TIMEOUT_S = 5.0
LOG_TAIL_LINES = 25


class SessionError(RuntimeError):
    """Starting or attaching did not produce a drivable session."""


def termination_signal(level: str, *, signals=None) -> int:
    """The signal that means `level` ("terminate" or "kill") on this platform.

    `signal.SIGKILL` does not exist on Windows, and referencing it there is an
    AttributeError in a cleanup path -- the worst place for one. On Windows os.kill sends
    TerminateProcess only for signals >= 2; signals 0 and 1 broadcast Ctrl+C / Ctrl+Break
    to the console process group instead, so they never name a termination. The hard level
    therefore degrades to SIGTERM (15), which does terminate; POSIX keeps the two-level
    escalation.
    """
    table = signal if signals is None else signals
    if level == "kill":
        return getattr(table, "SIGKILL", getattr(table, "SIGTERM"))
    return getattr(table, "SIGTERM")


def _signal_level(pid: int, level: str) -> None:
    try:
        os.kill(pid, termination_signal(level))
    except (ProcessLookupError, PermissionError):
        pass


def _terminate(pid: int) -> None:
    _signal_level(pid, "terminate")


def _hard_kill(pid: int) -> None:
    _signal_level(pid, "kill")


def _wait_exit(pid: int, timeout_s: float) -> bool:
    deadline = time.monotonic() + timeout_s
    while time.monotonic() < deadline:
        if not instances.is_process_alive(pid):
            return True
        time.sleep(0.2)
    return not instances.is_process_alive(pid)


@dataclass
class ProcessOps:
    """How this module observes and ends processes; tests replace these.

    Two levels, not two signals: `terminate` is the polite request to end, `kill` the
    one that cannot be ignored. Which OS signal each means is `termination_signal`'s
    business, so a caller (and a test) never names SIGKILL itself.
    """

    alive: Callable[[int], bool] = instances.is_process_alive
    terminate: Callable[[int], None] = _terminate
    kill: Callable[[int], None] = _hard_kill
    wait_exit: Callable[[int, float], bool] = _wait_exit


def _request_end(pid: int, level: str, ops: ProcessOps, process=None) -> None:
    """Ask one process to end. A child of ours goes through its own handle.

    `Popen.terminate()` / `Popen.kill()` are the cross-platform pair (TerminateProcess
    on Windows, SIGTERM/SIGKILL on POSIX) and they reap; a bare pid has only signals,
    which is why `ProcessOps` carries the two levels.
    """
    if process is not None:
        (process.terminate if level == "terminate" else process.kill)()
        return
    (ops.terminate if level == "terminate" else ops.kill)(pid)


def tail_log(path: Path | None, lines: int = LOG_TAIL_LINES) -> str:
    if path is None:
        return ""
    try:
        text = Path(path).read_text(encoding="utf-8", errors="replace")
    except OSError:
        return ""
    return "\n".join(text.splitlines()[-lines:])


def _with_log(message: str, log_path: Path | None) -> str:
    tail = tail_log(log_path)
    return f"{message}\n{tail}" if tail else message


def _not_drivable_message(instance: Instance, project: Path | str) -> str:
    return (
        f"instance pid {instance.pid} is running for {project} but serves no automation control "
        "port, so it cannot be driven.\nrestart it under control:\n"
        f"  ./ya control stop --project {project}\n"
        f"  ./ya control start --project {project}"
    )


def _drop_record(instance: Instance, ops: ProcessOps) -> None:
    if ops.alive(instance.pid):
        return
    try:
        os.unlink(instance.record_path)
    except OSError:
        pass


def _alive(pid: int, ops: ProcessOps, process=None) -> bool:
    """Is it still running? A child of ours is judged by its own handle.

    `kill(pid, 0)` succeeds for a zombie, and a child we started and never waited on
    becomes exactly that the instant it exits. Asking the Popen handle both answers
    correctly and reaps it, which is what makes "the instance is gone" true.
    """
    if process is not None:
        return process.poll() is None
    return ops.alive(pid)


def _wait_gone(pid: int, timeout_s: float, ops: ProcessOps, process=None) -> bool:
    if process is not None:
        try:
            process.wait(timeout=timeout_s)
            return True
        except subprocess.TimeoutExpired:
            return False
    return ops.wait_exit(pid, timeout_s)


@dataclass(frozen=True)
class StopOutcome:
    """How an instance ended, as a fact a caller can branch on.

    `escalated` is the part that matters downstream: a run that had to be signalled did
    not exit on its own, so an acceptance that reports "the engine exited 0" must not
    treat it as a clean pass. Callers read this instead of matching `summary`.
    """

    summary: str
    escalated: bool = False

    @property
    def clean(self) -> bool:
        return not self.escalated


def stop_instance(instance: Instance, *, ops: ProcessOps | None = None,
                  quit_timeout: float = 5.0, process=None) -> StopOutcome:
    """End one instance, escalating only as far as it takes.

    The polite path is the control channel (`quit`); a run that ignores it, or never had
    it, still has to end. Returning instead of escalating is how strays accumulate.
    `process` is the Popen handle when this session started the instance.

    The grace after `quit` is given even when the reply never arrives. A quit that ends
    with the connection gone is what an engine finishing its teardown looks like -- its
    listener closes before the process does -- so treating the missing reply as a refusal
    and signalling straight away would kill the very run that was exiting on its own.
    """
    ops = ops or ProcessOps()
    pid = instance.pid
    if not _alive(pid, ops, process):
        # Already gone (a runner whose test asked the engine to quit): nothing to
        # escalate, and saying "still alive" here would be a lie about a clean exit.
        _drop_record(instance, ops)
        return StopOutcome("already exited")

    outcome: StopOutcome | None = None
    if instance.drivable and _alive(pid, ops, process):
        replied = True
        try:
            RpcClient(instance.control_port, timeout=quit_timeout).quit()
        except (RpcError, ValueError):
            # The listener is gone or the reply was lost mid-teardown. Not a refusal:
            # wait below exactly as if it had answered.
            replied = False
        if _wait_gone(pid, STOP_GRACE_S, ops, process):
            outcome = StopOutcome(
                "asked it to quit; exited cleanly" if replied else
                "the quit reply never arrived, but it exited cleanly on its own")
    if outcome is None and _alive(pid, ops, process):
        _request_end(pid, "terminate", ops, process)
        if _wait_gone(pid, STOP_KILL_GRACE_S, ops, process):
            outcome = StopOutcome("did not quit on request; terminated", escalated=True)
    if outcome is None and _alive(pid, ops, process):
        _request_end(pid, "kill", ops, process)
        if _wait_gone(pid, STOP_KILL_GRACE_S, ops, process):
            outcome = StopOutcome("ignored the terminate request; killed", escalated=True)
    if outcome is None:
        # It survived the strongest thing this process can do to it. That is a failure,
        # and the record has to stay: it is the only thing that still names the instance,
        # so `control status` keeps listing it and a retry can target it again.
        raise SessionError(
            f"pid {pid} is still running after the hard kill; it refused to end "
            f"(mode {instance.mode}, project {instance.project}). Its instance record is kept: "
            "`./ya control status` still lists it, and stopping it again will retry.")
    _drop_record(instance, ops)
    return outcome


def _reap(pid: int, ops: ProcessOps, process=None) -> None:
    """End a process this call started; used on every failure path after Popen."""
    if not _alive(pid, ops, process):
        return
    _request_end(pid, "terminate", ops, process)
    if _wait_gone(pid, STOP_KILL_GRACE_S, ops, process):
        return
    _request_end(pid, "kill", ops, process)
    _wait_gone(pid, STOP_KILL_GRACE_S, ops, process)


def wait_for_own_record(pid: int, timeout_s: float, log_path: Path | None, *,
                        directory: Path | None = None,
                        ops: ProcessOps | None = None) -> Instance:
    """Wait for the record that belongs to pid, and for it to be drivable.

    The identity is the pid we created, so this cannot mistake another instance for
    ours the way a port probe can. A record that never gains a control port is a
    failure: an instance we started in order to drive it, that cannot be driven, is not
    a session.
    """
    ops = ops or ProcessOps()
    deadline = time.monotonic() + timeout_s
    seen: Instance | None = None
    while time.monotonic() < deadline:
        for instance in instances.read_records(directory):
            if instance.pid != pid:
                continue
            seen = instance
            if instance.drivable:
                return instance
        if not ops.alive(pid):
            raise SessionError(_with_log("engine exited during startup", log_path))
        time.sleep(READY_POLL_S)
    detail = ("the instance published itself but no automation control port"
              if seen is not None else "the instance never published itself")
    raise SessionError(_with_log(
        f"engine did not become ready within {timeout_s:g}s ({detail})", log_path))


class Session:
    """A drivable engine instance, and whether this process may end it."""

    def __init__(self, instance: Instance, *, owned: bool, client: RpcClient | None = None,
                 log_path: Path | None = None, notes: list[str] | None = None,
                 ops: ProcessOps | None = None, process=None):
        if not instance.drivable:
            raise SessionError(_not_drivable_message(instance, instance.project or "<no project>"))
        self.instance = instance
        self.owned = owned
        self.client = client or RpcClient(instance.control_port)
        self.log_path = log_path
        self.notes = list(notes or [])
        self._ops = ops or ProcessOps()
        # The Popen handle, when this session started the instance: it is both the
        # exact identity and the thing that has to be waited on so the OS reaps it.
        self._process = process
        self._closed = False
        # Set by close(): how the instance ended, and whether it had to be signalled.
        self.outcome: StopOutcome | None = None

    def __repr__(self) -> str:
        return f"Session(pid={self.pid}, port={self.port}, owned={self.owned})"

    @property
    def pid(self) -> int:
        return self.instance.pid

    @property
    def port(self) -> int:
        return self.instance.control_port

    @property
    def mode(self) -> str:
        return self.instance.mode

    @property
    def project(self) -> str:
        return self.instance.project

    @property
    def exit_code(self) -> int | None:
        """The exit status of the process this session started; None when it did not."""
        if self._process is None:
            return None
        return self._process.poll()

    def call(self, method: str, params: dict | None = None, timeout: float | None = None):
        """A native automation method; the result value unchanged."""
        return self.client.method(method, params, timeout)

    def command(self, name: str, args: dict | None = None, timeout: float | None = None):
        """A registered script command; the result value unchanged."""
        return self.client.command(name, args, timeout)

    def eval_js(self, source: str, timeout: float | None = None):
        return self.client.eval_js(source, timeout)

    def wait_listening(self, timeout_s: float = DEFAULT_STARTUP_TIMEOUT_S) -> None:
        """Wait until our own port accepts connections.

        The record says which port the run asked for; it does not prove the listener is
        up yet. Identity is already settled by the pid, so this is only about the last
        few milliseconds of startup -- and about failing when they never come.
        """
        deadline = time.monotonic() + timeout_s
        while time.monotonic() < deadline:
            try:
                with socket.create_connection((self.client.host, self.port), timeout=1.0):
                    return
            except OSError:
                if not _alive(self.pid, self._ops, self._process):
                    raise SessionError(_with_log(
                        "engine exited before it accepted automation calls", self.log_path))
                time.sleep(LISTEN_POLL_S)
        raise SessionError(_with_log(
            f"engine never accepted a connection on its control port {self.port} "
            f"within {timeout_s:g}s", self.log_path))

    def close(self, *, stop: bool | None = None) -> list[str]:
        """End what this session owns; an attached instance is left running.

        `stop=True` forces the stop for callers that explicitly make that decision. The
        default follows `owned`, so a cleanup path can never end a run somebody else is
        driving.
        """
        if stop is None:
            stop = self.owned
        if not stop:
            if not self.owned:
                self.notes.append(f"left the attached instance running (pid {self.pid})")
            return list(self.notes)
        if self._closed:
            return list(self.notes)
        # `_closed` is set AFTER the stop: a refused instance has to remain a session
        # that can be retried, and marking it closed first is how a failed cleanup
        # turns into a silent success on the second call.
        outcome = stop_instance(self.instance, ops=self._ops, process=self._process)
        self._closed = True
        self.outcome = outcome
        self.notes.append(f"pid {self.pid}: " + outcome.summary)
        return list(self.notes)

    def stop(self) -> list[str]:
        """Explicitly end this instance, even when it was attached."""
        return self.close(stop=True)

    def __enter__(self) -> "Session":
        return self

    def __exit__(self, exc_type, exc, traceback) -> None:
        self.close()


def attach(project: Path | str, mode: str | None = None, *, directory: Path | None = None,
           ops: ProcessOps | None = None,
           timeout: float = ATTACH_TIMEOUT_S) -> Session:
    """Attach to the live instance for a project; never start one.

    "Attached" means a session whose port answers *now*: an instance that is already
    up either accepts the connection or is not drivable, which is why the wait here is
    short. A failure never ends anything -- the instance belongs to whoever started it.
    """
    ops = ops or ProcessOps()
    live, _stale = instances.select(project, mode, directory, alive=ops.alive)
    drivable = [instance for instance in live if instance.drivable]
    if drivable:
        instance = drivable[0]
        session = Session(instance, owned=False, client=RpcClient(instance.control_port), ops=ops)
        _verify_listening(session, timeout, borrowed=True)
        return session
    if live:
        raise SessionError(_not_drivable_message(live[0], project))
    raise SessionError(
        f"no live instance for {project} ({mode or MODE_EDITOR}). start one first:\n"
        f"  ./ya control start --project {project}"
    )


def start(project: Path | str, mode: str = MODE_EDITOR, *, launch: EngineLaunch | None = None,
          lifetime: float = DEFAULT_LIFETIME_S,
          startup_timeout: float = DEFAULT_STARTUP_TIMEOUT_S,
          port: int | None = None, focus: bool = False,
          engine_args: tuple[str, ...] | list[str] = (),
          directory: Path | None = None, log_path: Path | None = None,
          ops: ProcessOps | None = None) -> Session:
    """Return a drivable session: attach to the live instance, or start exactly one.

    A second engine on one project is refused by the engine's own claim, so the useful
    answer is always the instance that is already there. When that instance has no
    control port this raises instead of returning it: "start" asks for a session, and
    there is none to hand back.

    `launch=None` means "the engine of this checkout". Resolving it reads the configured
    graph, so the resolution, the spawn and the readiness wait all happen inside the
    build package's shared checkout lease -- and that lease is taken HERE, so every entry
    that starts an engine inherits the same boundary instead of each caller remembering
    it. An explicit `EngineLaunch` (a fake engine, a hand-built binary) is taken as given:
    it needs no graph read, so it takes no lease and cannot pretend to.
    """
    project_path = Path(project)
    ops = ops or ProcessOps()

    live, stale = instances.select(project_path, mode, directory, alive=ops.alive)
    drivable = [instance for instance in live if instance.drivable]
    if drivable:
        instance = drivable[0]
        notes = ["already running, attaching instead of starting another one"
                 + (f" (dropped {stale} stale record(s))" if stale else "") + ":",
                 "  " + instance.describe()]
        session = Session(instance, owned=False, client=RpcClient(instance.control_port),
                          notes=notes, ops=ops)
        # A record names the port the run asked for, not one that answers. The success
        # criterion is the same for a borrowed instance as for a started one; what
        # differs is the failure: it is not ours to stop, so nothing is signalled.
        _verify_listening(session, startup_timeout, borrowed=True)
        return session
    if live:
        raise SessionError(_not_drivable_message(live[0], project_path))

    # A game instance has no fixed control port; a caller asking for a session is
    # asking for a drivable one, so allocate the port here instead of starting an
    # engine nobody can call. The editor keeps its own fixed port (launch_command
    # passes no flag for it), which is what lets this tool and a hand-launched
    # editor agree.
    if port is None and mode != MODE_EDITOR:
        port = ports.free_tcp_port()

    # The lease covers resolution -> spawn -> ready, and it is released as soon as this
    # returns. ExitStack keeps the failure path in one place: the process we created is
    # ours to end, and the lease unwinds with it.
    with ExitStack() as stack:
        if launch is None:
            stack.enter_context(reading_lease())
            launch = default_launch()

        command = launch_command(launch.binary, project_path, mode, port, lifetime,
                                 focus, engine_args)
        log = (Path(log_path) if log_path is not None
               else _default_log_path(launch.workspace, mode, project_path))
        log.parent.mkdir(parents=True, exist_ok=True)
        notes = ["starting: " + " ".join(command)]

        with open(log, "w", encoding="utf-8") as handle:
            process = process_launcher.spawn(
                command, cwd=str(launch.workspace), env=launch.env, stdin=subprocess.DEVNULL,
                stdout=handle, stderr=subprocess.STDOUT,
                # Survives the shell / tool call that launched it, so one instance
                # outlives the command that asked for it -- paired with the lifetime
                # ceiling, which is what keeps that from being forever.
                start_new_session=True,
            )
        try:
            instance = wait_for_own_record(process.pid, startup_timeout, log,
                                           directory=directory, ops=ops)
            session = Session(instance, owned=True, client=RpcClient(instance.control_port),
                              log_path=log, notes=notes, ops=ops, process=process)
            session.wait_listening(startup_timeout)
            return session
        except BaseException:
            # Exit, timeout or Ctrl+C: the process we created is ours to end. Leaving it
            # would hold the project claim, the port and the GPU for its whole lifetime.
            _reap(process.pid, ops, process)
            raise


def _verify_listening(session: "Session", timeout: float, *, borrowed: bool) -> None:
    """A session is usable only when its port answers. Failure ends nothing here.

    `borrowed` says the instance belongs to somebody else: the message then has to
    say so, because the natural next step for a dead instance (stop it) is not this
    process's to take.
    """
    try:
        session.wait_listening(timeout)
    except SessionError as exc:
        if not borrowed:
            raise
        raise SessionError(
            f"{exc}\nthe record is live but nothing answers on that port; this process did not "
            "start it, so it is left running. `./ya control stop --project <project>` if it "
            "is yours.") from exc


def _default_log_path(workspace: Path, mode: str, project: Path) -> Path:
    return (Path(workspace) / "Engine" / "Saved" / "Automation"
            / f"control-{mode}-{project.stem}.log")


def instance_exit_status(session: "Session") -> tuple[bool, str]:
    """Did the instance this session started end on its own terms?

    An acceptance runner's report needs three separate facts that are easy to blur: the
    test asserted (its own exit code), the engine ended without being signalled, and the
    engine's own exit code was 0. This answers the last two, so every runner states them
    the same way instead of copying the policy.
    """
    if session.outcome is None:
        return False, "the instance was never stopped, so there is no exit to report"
    if not session.outcome.clean:
        return False, (f"the instance did not exit on its own ({session.outcome.summary}); "
                       "a signalled teardown is not a clean pass")
    exit_code = session.exit_code
    if exit_code is None:
        return False, ("the instance was not started by this process: there is no exit code "
                       "to claim")
    if exit_code != 0:
        return False, f"the engine exited with {exit_code}"
    return True, "the engine exited 0 on its own"


@dataclass
class StopReport:
    """What a stop attempt achieved, as data rather than as English to grep.

    `failed` holds the instances that are still running: their records are intact, so
    a caller reports the failure (and exits non-zero) by looking here, never by matching
    a message. That is why the wording of an outcome is free to change.
    """

    notes: list[str]
    failed: tuple[Instance, ...] = ()

    @property
    def all_stopped(self) -> bool:
        return not self.failed


def stop_matching(project: Path | str | None = None, mode: str | None = None, *,
                  all_instances: bool = False, directory: Path | None = None,
                  ops: ProcessOps | None = None) -> StopReport:
    """Stop the matching instance(s); one note per instance plus what refused to end."""
    if project is None and not all_instances:
        raise SessionError("stopping needs a project, or all_instances=True")
    ops = ops or ProcessOps()
    live, stale = instances.select(project, mode, directory, alive=ops.alive)
    if not live:
        return StopReport([f"nothing to stop (dropped {stale} record(s) of exited processes)"])
    notes: list[str] = []
    failed: list[Instance] = []
    for instance in live:
        notes.append(f"stopping pid {instance.pid} ({instance.mode}, {instance.project})")
        try:
            notes.append("  " + stop_instance(instance, ops=ops).summary)
        except SessionError as exc:
            notes.append("  " + str(exc).splitlines()[0])
            failed.append(instance)
    return StopReport(notes, tuple(failed))
