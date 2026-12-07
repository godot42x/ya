"""Session lifecycle: attach vs start, drivability, ownership, cleanup.

Run from the Script directory:

    cd Script && uv run --python 3.12 python -m unittest discover -t . -s ya_tools/control

The launch cases run a real child process (fake_engine.py, written into the test's
temp directory) so the wire contract, the record file and the cleanup are exercised
end to end. The stop cases inject ProcessOps, because timing an escalation against a
real process would test the scheduler, not the policy.
"""

from __future__ import annotations

import contextlib
import json
import os
import signal
import stat
import subprocess
import sys
import tempfile
import time
import types
import unittest
from pathlib import Path
from unittest import mock

from . import instances, ports, session as session_module
from .instances import Instance
from .launch import EngineLaunch
from .rpc import RpcTimeout
from .test_rpc import FakeEngine, reply_ok

FAKE_ENGINE = r'''#!/usr/bin/env python3
"""A stand-in engine: publishes a record, answers automation calls."""

import json
import os
import socket
import sys
import time


def option(name, default=None):
    for value in sys.argv[1:]:
        if value.startswith(name + "="):
            return value.split("=", 1)[1]
    return default


def _free_port():
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as sock:
        sock.bind(("127.0.0.1", 0))
        return int(sock.getsockname()[1])


def serve():
    directory = os.environ["FAKE_INSTANCE_DIR"]
    # A real engine keeps listening on its own fixed port when the caller does not
    # name one, so the stand-in has to pick one too; otherwise every test that
    # starts without --port would model an engine nobody can drive.
    port = int(option("--automation-control-port", "0") or 0) or _free_port()
    project = option("--ya-project", "")
    mode = "editor" if "--editor" in sys.argv else "game"
    serves = os.environ.get("FAKE_SERVES", "1") == "1"
    listening = serves and os.environ.get("FAKE_NOLISTEN", "0") != "1"
    pid = int(os.environ.get("FAKE_RECORD_PID") or os.getpid())

    if os.environ.get("FAKE_ARGV_FILE"):
        with open(os.environ["FAKE_ARGV_FILE"], "w", encoding="utf-8") as handle:
            json.dump(sys.argv, handle)

    record = os.path.join(directory, "fake-" + str(pid) + ".instance.json")
    with open(record, "w", encoding="utf-8") as handle:
        handle.write("\n".join([
            "key=fake-" + str(pid),
            "project=" + project,
            "mode=" + mode,
            "pid=" + str(pid),
            "controlPort=" + str(port if serves else 0),
            "startedAtUnixMs=" + str(int(time.time() * 1000)),
        ]))

    if not listening:
        while True:
            time.sleep(0.05)

    listener = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    listener.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    listener.bind(("127.0.0.1", port))
    listener.listen(8)
    while True:
        connection, _address = listener.accept()
        with connection:
            raw = b""
            while b"\n" not in raw:
                chunk = connection.recv(65536)
                if not chunk:
                    break
                raw += chunk
            if not raw:
                continue
            request = json.loads(raw.split(b"\n", 1)[0].decode("utf-8"))

            if request.get("method") == "quit":
                try:
                    os.unlink(record)
                except OSError:
                    pass
                if os.environ.get("FAKE_QUIT_CLOSES_FIRST") == "1":
                    # What a real engine's teardown looks like from the client: the
                    # listener is gone and no reply is written, while the process keeps
                    # running for a moment before it exits 0.
                    listener.close()
                    time.sleep(float(os.environ.get("FAKE_LATE_EXIT", "1.0")))
                    return

            reply = {"id": request.get("id"), "ok": True,
                     "result": {"method": request.get("method"), "params": request.get("params")}}
            connection.sendall((json.dumps(reply) + "\n").encode("utf-8"))
            if request.get("method") == "quit":
                return


if __name__ == "__main__":
    serve()
'''


class WorkspaceTestCase(unittest.TestCase):
    """A temp checkout holding the fake engine, its records and its logs."""

    def setUp(self):
        self._tmp = tempfile.TemporaryDirectory()
        self.workspace = Path(self._tmp.name)
        self.directory = self.workspace / "instances"
        self.directory.mkdir()
        self.engine = self.workspace / "fake-engine"
        self.engine.write_text(FAKE_ENGINE, encoding="utf-8")
        self.engine.chmod(self.engine.stat().st_mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)
        self.argv_file = self.workspace / "argv.json"
        self._children = []
        self.project = self.workspace / "Example" / "P.yaproject"
        self.project.parent.mkdir(parents=True)
        self.project.write_text("{}", encoding="utf-8")

    def tearDown(self):
        # Anything a failing case left behind would become the next case's "live
        # instance". Only this test's own project and children are ended: a record
        # written for some other pid is another process's fact, not ours to kill.
        for record in instances.read_records(self.directory):
            if record.project != str(self.project) or record.pid == os.getpid():
                continue
            try:
                # SIGKILL does not exist on Windows; the platform's hard level is SIGTERM,
                # which os.kill turns into TerminateProcess there.
                os.kill(record.pid, session_module.termination_signal("kill"))
            except OSError:
                pass
        for child in self._children:
            if child.poll() is None:
                child.kill()
                child.wait(timeout=5.0)
        self._tmp.cleanup()

    def launch(self, **env):
        environment = dict(os.environ)
        environment["FAKE_INSTANCE_DIR"] = str(self.directory)
        environment["FAKE_ARGV_FILE"] = str(self.argv_file)
        environment.update({key: str(value) for key, value in env.items()})
        return EngineLaunch(binary=self.engine, workspace=self.workspace, env=environment)

    def start(self, launch=None, **kwargs):
        kwargs.setdefault("startup_timeout", 15.0)
        kwargs.setdefault("lifetime", 120.0)
        return session_module.start(self.project, kwargs.pop("mode", "game"),
                                    launch=launch or self.launch(),
                                    directory=self.directory, **kwargs)

    def spy_ops(self, levels=None):
        """Real signals, recorded by level (terminate / kill), so the test can see both."""
        levels = [] if levels is None else levels

        def record(level):
            def send(pid):
                levels.append((level, pid))
                session_module._signal_level(pid, level)
            return send

        return session_module.ProcessOps(terminate=record("terminate"),
                                         kill=record("kill"))

    def records(self):
        return instances.read_records(self.directory)

    def argv(self):
        return list(json.loads(self.argv_file.read_text(encoding="utf-8")))


class StartTest(WorkspaceTestCase):
    def test_start_hands_back_an_owned_drivable_session(self):
        session = self.start()
        try:
            self.assertTrue(session.owned)
            self.assertGreater(session.port, 0)
            self.assertEqual(session.mode, "game")
            self.assertTrue(any(note.startswith("starting:") for note in session.notes))
            self.assertEqual(session.call("ping"), {"method": "ping", "params": {}})
            self.assertEqual(session.command("scene.get_active"),
                             {"method": "invoke",
                              "params": {"name": "scene.get_active", "args": {}}})
        finally:
            notes = session.close()
        self.assertIn("exited cleanly", "\n".join(notes))
        self.assertEqual(self.records(), [])

    def test_the_launch_carries_a_project_a_ceiling_and_no_focus(self):
        session = self.start(lifetime=120.0)
        try:
            argv = self.argv()
        finally:
            session.close()
        self.assertGreaterEqual(len(argv), 4)
        self.assertTrue(any(str(self.project) in argument for argument in argv))
        self.assertIn("--max-lifetime-seconds=120", argv)
        self.assertIn("--no-focus", argv)
        self.assertNotIn("--editor", argv)
        # The engine owns its port, so a launch that names none is the normal case.
        self.assertFalse(any(a.startswith("--automation-control-port=") for a in argv))

    def test_an_explicit_port_is_forwarded_to_the_engine(self):
        session = self.start(port=8123)
        try:
            argv = self.argv()
        finally:
            session.close()
        self.assertIn("--automation-control-port=8123", argv)

    def test_an_editor_mode_start_passes_the_editor_flag(self):
        session = self.start(mode="editor")
        try:
            argv = self.argv()
        finally:
            session.close()
        self.assertIn("--editor", argv)

    def test_a_second_start_attaches_instead_of_starting_another(self):
        owned = self.start()
        try:
            attached = self.start(launch=EngineLaunch(binary=self.workspace / "missing",
                                                      workspace=self.workspace,
                                                      env=dict(os.environ)))
            self.assertFalse(attached.owned)
            self.assertEqual(attached.pid, owned.pid)
            self.assertEqual(attached.port, owned.port)
            self.assertTrue(any("attaching instead" in note for note in attached.notes))

            # Closing an attached session must not end the instance it borrowed.
            attached.close()
            self.assertTrue(instances.is_process_alive(owned.pid))
        finally:
            owned.close()
        self.assertFalse(instances.is_process_alive(owned.pid))

    def test_a_live_instance_without_a_control_port_is_refused_not_reported(self):
        # A real live process with no automation port: the shape a person sees when
        # they ran ./ya run by hand and then asked control to drive it.
        idle = subprocess.Popen([sys.executable, "-c", "import time; time.sleep(30)"])
        self._children.append(idle)
        (self.directory / "live-1.instance.json").write_text("\n".join([
            "key=live", "project=" + str(self.project), "mode=game",
            "pid=" + str(idle.pid), "controlPort=0", "startedAtUnixMs=1",
        ]), encoding="utf-8")
        with self.assertRaises(session_module.SessionError) as caught:
            self.start(launch=EngineLaunch(binary=self.workspace / "missing",
                                           workspace=self.workspace, env=dict(os.environ)))
        self.assertIn("cannot be driven", str(caught.exception))
        self.assertIsNone(idle.poll(), "a refused instance is not ours to stop")

    def test_an_instance_that_never_publishes_a_port_is_ended(self):
        levels = []
        ops = self.spy_ops(levels)
        with self.assertRaises(session_module.SessionError) as caught:
            self.start(launch=self.launch(FAKE_SERVES=0), startup_timeout=2.0, ops=ops)
        self.assertIn("no automation control port", str(caught.exception))
        # The child is ours, so cleanup goes through its Popen handle (which also
        # reaps it); pid-level signals are only for instances we did not start.
        self.assertEqual(levels, [])
        recorded = self.records()
        self.assertTrue(recorded, "the engine did publish a record before failing")
        self.assertTrue(all(not instances.is_process_alive(record.pid) for record in recorded))

    def test_an_instance_that_never_accepts_a_connection_is_ended(self):
        levels = []
        ops = self.spy_ops(levels)
        with self.assertRaises(session_module.SessionError) as caught:
            self.start(launch=self.launch(FAKE_NOLISTEN=1), startup_timeout=2.0, ops=ops)
        self.assertIn("never accepted a connection", str(caught.exception))
        self.assertEqual(levels, [])  # ended through the Popen handle, not a pid signal
        recorded = self.records()
        self.assertTrue(recorded)
        self.assertTrue(all(not instances.is_process_alive(record.pid) for record in recorded))

    def test_a_record_for_another_pid_is_never_mistaken_for_ours(self):
        with self.assertRaises(session_module.SessionError) as caught:
            self.start(launch=self.launch(FAKE_RECORD_PID=999999), startup_timeout=0.8)
        self.assertIn("never published itself", str(caught.exception))
        # The record that IS there belongs to another pid; nothing adopted it.
        self.assertEqual([record.pid for record in self.records()], [999999])


class NotListeningTest(WorkspaceTestCase):
    """A live record with a positive port that nobody answers is not a session."""

    def publish_idle_instance(self):
        """A real live process plus a record pointing at a port with no listener."""
        idle = subprocess.Popen([sys.executable, "-c", "import time; time.sleep(30)"])
        self._children.append(idle)
        silent_port = ports.free_tcp_port()
        (self.directory / "live-1.instance.json").write_text("\n".join([
            "key=live", "project=" + str(self.project), "mode=game",
            "pid=" + str(idle.pid), "controlPort=" + str(silent_port), "startedAtUnixMs=1",
        ]), encoding="utf-8")
        return idle

    def test_attach_refuses_it_and_leaves_it_running(self):
        idle = self.publish_idle_instance()
        with self.assertRaises(session_module.SessionError) as caught:
            session_module.attach(self.project, "game", directory=self.directory, timeout=0.4)
        self.assertIn("nothing answers", str(caught.exception))
        self.assertIn("left running", str(caught.exception))
        self.assertIsNone(idle.poll(), "attaching must never stop somebody else's instance")

    def test_start_refuses_it_instead_of_reporting_a_borrowed_session(self):
        idle = self.publish_idle_instance()
        with self.assertRaises(session_module.SessionError) as caught:
            self.start(launch=EngineLaunch(binary=self.workspace / "missing",
                                          workspace=self.workspace, env=dict(os.environ)),
                       startup_timeout=0.4)
        self.assertIn("nothing answers", str(caught.exception))
        self.assertIsNone(idle.poll(), "a borrowed instance is not ended by a failed start")


class AttachTest(unittest.TestCase):
    def test_attach_without_a_live_instance_says_to_start_one(self):
        with tempfile.TemporaryDirectory() as directory:
            with self.assertRaises(session_module.SessionError) as caught:
                session_module.attach("/nowhere/p.yaproject", "game", directory=Path(directory))
        self.assertIn("start one first", str(caught.exception))

    def test_wait_for_own_record_returns_our_record_not_the_newest(self):
        with tempfile.TemporaryDirectory() as directory:
            directory = Path(directory)
            for pid, started in ((11, 1), (22, 2)):
                (directory / ("r-" + str(pid) + ".instance.json")).write_text("\n".join([
                    "key=k", "project=/p", "mode=game", "pid=" + str(pid),
                    "controlPort=8123", "startedAtUnixMs=" + str(started),
                ]), encoding="utf-8")
            record = session_module.wait_for_own_record(11, 1.0, None, directory=directory)
            self.assertEqual(record.pid, 11)


class StopTest(unittest.TestCase):
    """The escalation policy, with time and signals injected."""

    def instance(self, **kwargs):
        values = dict(pid=4321, key="k", mode="game", project="/p", control_port=0,
                      started_at_unix_ms=1, record_path=Path("/tmp/does-not-exist.instance.json"))
        values.update(kwargs)
        return Instance(**values)

    def ops(self, wait_exit, levels):
        return session_module.ProcessOps(
            alive=lambda pid: True,
            terminate=lambda pid: levels.append("terminate"),
            kill=lambda pid: levels.append("kill"),
            wait_exit=wait_exit,
        )

    def test_a_run_without_a_control_port_is_terminated(self):
        levels = []
        outcome = session_module.stop_instance(
            self.instance(), ops=self.ops(lambda pid, timeout: True, levels))
        self.assertEqual(outcome.summary, "did not quit on request; terminated")
        self.assertTrue(outcome.escalated, "a signalled end is not a clean one")
        self.assertEqual(levels, ["terminate"])

    def test_a_run_that_ignores_every_level_is_a_reported_failure(self):
        levels = []
        with self.assertRaises(session_module.SessionError) as caught:
            session_module.stop_instance(
                self.instance(), ops=self.ops(lambda pid, timeout: False, levels))
        self.assertEqual(levels, ["terminate", "kill"])
        self.assertIn("still running", str(caught.exception))
        self.assertIn("record is kept", str(caught.exception))

    def test_a_drivable_instance_is_asked_to_quit_first(self):
        with FakeEngine(lambda request, connection: reply_ok(None, connection)) as engine:
            levels = []
            ops = session_module.ProcessOps(
                alive=lambda pid: True,
                terminate=lambda pid: self.fail("must not terminate"),
                kill=lambda pid: self.fail("must not kill"),
                wait_exit=lambda pid, timeout: True,
            )
            outcome = session_module.stop_instance(self.instance(control_port=engine.port), ops=ops)
            self.assertEqual(outcome.summary, "asked it to quit; exited cleanly")
            self.assertTrue(outcome.clean)
            self.assertEqual([request["method"] for request in engine.requests], ["quit"])
            self.assertEqual(levels, [])

    def test_an_instance_that_already_exited_is_not_reported_as_alive(self):
        ops = session_module.ProcessOps(
            alive=lambda pid: False,
            terminate=lambda pid: self.fail("must not terminate"),
            kill=lambda pid: self.fail("must not kill"),
            wait_exit=lambda pid, timeout: True,
        )
        outcome = session_module.stop_instance(self.instance(control_port=8128), ops=ops)
        self.assertEqual(outcome.summary, "already exited")
        self.assertTrue(outcome.clean)


class TerminationSignalTest(unittest.TestCase):
    """The hard level must exist on platforms without SIGKILL (Windows)."""

    @unittest.skipUnless(hasattr(signal, "SIGKILL"), "POSIX is where SIGKILL exists")
    def test_posix_keeps_the_two_level_escalation(self):
        self.assertEqual(session_module.termination_signal("terminate"), signal.SIGTERM)
        self.assertEqual(session_module.termination_signal("kill"), signal.SIGKILL)

    def test_a_platform_without_sigkill_degrades_the_hard_level(self):
        class WindowsSignals:  # what the Windows `signal` module actually has
            SIGTERM = 15
            SIGINT = 2

        self.assertEqual(session_module.termination_signal("terminate", signals=WindowsSignals), 15)
        self.assertEqual(session_module.termination_signal("kill", signals=WindowsSignals), 15)

    def test_stop_matching_refuses_to_guess(self):
        with self.assertRaises(session_module.SessionError):
            session_module.stop_matching(None, None)

    def test_stop_matching_reports_an_empty_field(self):
        with tempfile.TemporaryDirectory() as directory:
            report = session_module.stop_matching(None, None, all_instances=True,
                                                  directory=Path(directory))
        self.assertIn("nothing to stop", report.notes[0])
        self.assertTrue(report.all_stopped)


class RefusingRunnerTest(WorkspaceTestCase):
    """A process that ignores every level: the failure is data, the record survives.

    `terminate`/`kill` are no-ops here, which is how a real unkillable instance (a wedged
    driver, a permission problem) looks from this side. The point is that the failure is
    reported and the registry entry is kept -- it is the only thing that still names the
    pid, so dropping it would turn "could not stop" into "nothing there".
    """

    def refusing_instance(self):
        child = subprocess.Popen([sys.executable, "-c", "import time; time.sleep(300)"])
        self._children.append(child)
        record = self.directory / "refuses-1.instance.json"
        # A positive port (with nothing behind it) keeps the record "drivable", which is
        # what lets a Session exist at all; the quit attempt then fails to connect and the
        # escalation below is what the test is about.
        record.write_text("\n".join([
            "key=refuses", "project=" + str(self.project), "mode=game",
            "pid=" + str(child.pid), "controlPort=" + str(ports.free_tcp_port()),
            "startedAtUnixMs=1",
        ]), encoding="utf-8")
        instance = instances.read_records(self.directory)[0]
        ops = session_module.ProcessOps(
            alive=instances.is_process_alive,
            terminate=lambda pid: None,   # accepted, ignored
            kill=lambda pid: None,        # accepted, ignored
            wait_exit=lambda pid, timeout: False,
        )
        return child, record, instance, ops

    def test_a_refused_stop_raises_and_keeps_the_record(self):
        child, record, instance, ops = self.refusing_instance()
        with self.assertRaises(session_module.SessionError) as caught:
            session_module.stop_instance(instance, ops=ops)
        self.assertIn("still running", str(caught.exception))
        self.assertTrue(record.exists(), "the record is the only way back to that pid")
        self.assertIsNone(child.poll(), "nothing may claim it ended a process that is alive")

    def test_a_refused_stop_can_be_retried_and_then_succeeds(self):
        child, record, instance, ops = self.refusing_instance()
        for _attempt in range(2):
            with self.assertRaises(session_module.SessionError):
                session_module.stop_instance(instance, ops=ops)
            self.assertTrue(record.exists())
        # The real end, as a person would do it: the retry path must still work afterwards.
        child.kill()
        child.wait(timeout=10)
        self.assertEqual(session_module.stop_instance(instance).summary, "already exited")
        self.assertFalse(record.exists())

    def test_a_refused_close_leaves_the_session_retryable(self):
        child, record, instance, ops = self.refusing_instance()
        session = session_module.Session(instance, owned=True, ops=ops)
        with self.assertRaises(session_module.SessionError):
            session.close()
        # A second close must try again, not answer "already closed".
        with self.assertRaises(session_module.SessionError):
            session.close()
        self.assertTrue(record.exists())
        child.kill()
        child.wait(timeout=10)
        self.assertIn("already exited", "\n".join(session.close()))

    def test_stop_matching_reports_which_instance_refused(self):
        child, record, _instance, ops = self.refusing_instance()
        report = session_module.stop_matching(self.project, "game",
                                              directory=self.directory, ops=ops)
        self.assertFalse(report.all_stopped)
        self.assertEqual([instance.pid for instance in report.failed], [child.pid])
        self.assertTrue(record.exists())


class DefaultLaunchLeaseTest(WorkspaceTestCase):
    """`start(launch=None)` resolves this checkout's engine inside the build lease.

    The lease is taken by the shared entry, not by each caller, and it is released as
    soon as the session is ready. An explicit `EngineLaunch` (a fake or a hand-built
    binary) is taken as given: it reads no configured graph, so it takes no lease.
    """

    def fake_build_package(self, events):
        targets = types.ModuleType("ya_tools.build.targets")

        def artifact(name, *, override=None, must_exist=True, checkout=None):
            events.append(("artifact", name))
            return self.engine

        targets.artifact = artifact

        workspace = types.ModuleType("ya_tools.build.workspace")
        workspace.CHECKOUT = self.workspace
        workspace.child_env = lambda base=None: dict(
            os.environ,
            FAKE_INSTANCE_DIR=str(self.directory),
            FAKE_ARGV_FILE=str(self.argv_file),
        )

        @contextlib.contextmanager
        def reading(command="", *, checkout=None, timeout=None):
            events.append(("lease-enter", str(checkout)))
            try:
                yield
            finally:
                events.append(("lease-exit",))

        lease = types.ModuleType("ya_tools.build.lease")
        lease.reading = reading

        package = types.ModuleType("ya_tools.build")
        package.targets = targets
        package.workspace = workspace
        package.lease = lease
        return {"ya_tools.build": package,
                "ya_tools.build.targets": targets,
                "ya_tools.build.workspace": workspace,
                "ya_tools.build.lease": lease}

    def test_an_omitted_launch_is_resolved_inside_the_lease_and_released_when_ready(self):
        events = []
        with mock.patch.dict(sys.modules, self.fake_build_package(events)):
            session = session_module.start(self.project, "game", directory=self.directory,
                                           startup_timeout=15.0, lifetime=120.0)
            try:
                self.assertTrue(session.owned)
                self.assertGreater(session.port, 0)
                # Resolution happened inside the lease, and the lease was released by the
                # time start() returned: the engine runs outside it.
                self.assertEqual(events[0], ("lease-enter", str(self.workspace)))
                self.assertEqual(events[1], ("artifact", "ya-runtime"))
                self.assertEqual(events[-1], ("lease-exit",))
                self.assertEqual(session.call("ping"), {"method": "ping", "params": {}})
            finally:
                session.close()

    def test_an_explicit_launch_reads_no_configured_graph(self):
        events = []
        with mock.patch.dict(sys.modules, self.fake_build_package(events)):
            session = self.start()  # explicit EngineLaunch from the fixture
            try:
                self.assertEqual(events, [], "an explicit binary must not query the graph")
            finally:
                session.close()


class SlowTeardownTest(WorkspaceTestCase):
    """A quit whose reply never arrives is a teardown in progress, not a refusal.

    The engines in the isolated runners quit from inside their own test, so the runner's
    cleanup sends a second quit -- into a listener that has already closed -- while the
    process is still exiting. Signalling at that moment kills the run that was finishing
    cleanly, which is what these cases pin.
    """

    def test_a_quit_without_a_reply_is_waited_out_instead_of_signalled(self):
        session = self.start(launch=self.launch(FAKE_QUIT_CLOSES_FIRST=1, FAKE_LATE_EXIT="1.0"))
        started = time.monotonic()
        session.close()
        elapsed = time.monotonic() - started

        # The decisive evidence: an escalated stop leaves -SIGTERM in exit_code, a natural
        # exit leaves the engine's own 0.
        self.assertEqual(session.exit_code, 0,
                         "the engine exited on its own; a SIGTERM would leave -15 here")
        self.assertIsNotNone(session.outcome)
        self.assertTrue(session.outcome.clean)
        self.assertIn("quit reply never arrived", session.outcome.summary)
        self.assertGreaterEqual(elapsed, 0.9, "the grace period has to be waited out")

    def test_a_second_quit_reaching_a_closed_listener_still_ends_cleanly(self):
        session = self.start(launch=self.launch(FAKE_QUIT_CLOSES_FIRST=1, FAKE_LATE_EXIT="0.6"))
        # The test inside the engine already asked it to quit.
        with self.assertRaises(RpcTimeout):
            session.client.quit(timeout=0.2)
        session.close()
        self.assertEqual(session.exit_code, 0)
        self.assertTrue(session.outcome.clean)


class ExitStatusTest(unittest.TestCase):
    """What an acceptance runner may claim about the instance it started.

    The helper reads exactly two facts, so the cases below are the whole contract: a
    signalled teardown is never a clean pass, and a missing exit code is not 0.
    """

    def session(self, outcome, exit_code):
        return types.SimpleNamespace(outcome=outcome, exit_code=exit_code)

    def test_a_natural_zero_exit_is_the_only_clean_pass(self):
        ok, detail = session_module.instance_exit_status(
            self.session(session_module.StopOutcome("asked it to quit; exited cleanly"), 0))
        self.assertTrue(ok)
        self.assertIn("exited 0", detail)

    def test_a_signalled_teardown_is_not_a_clean_pass(self):
        ok, detail = session_module.instance_exit_status(
            self.session(session_module.StopOutcome("did not quit on request; terminated",
                                                   escalated=True), 0))
        self.assertFalse(ok)
        self.assertIn("did not exit on its own", detail)

    def test_an_instance_that_was_never_stopped_has_no_verdict(self):
        ok, detail = session_module.instance_exit_status(self.session(None, None))
        self.assertFalse(ok)
        self.assertIn("never stopped", detail)

    def test_an_instance_this_process_did_not_start_has_no_exit_code(self):
        ok, detail = session_module.instance_exit_status(
            self.session(session_module.StopOutcome("already exited"), None))
        self.assertFalse(ok)
        self.assertIn("not started by this process", detail)

    def test_a_non_zero_engine_exit_is_reported_with_its_code(self):
        ok, detail = session_module.instance_exit_status(
            self.session(session_module.StopOutcome("already exited"), 3))
        self.assertFalse(ok)
        self.assertIn("exited with 3", detail)


class ReapTest(unittest.TestCase):
    def test_a_reaper_uses_both_levels_on_a_process_that_ignores_the_request(self):
        levels = []
        ops = session_module.ProcessOps(alive=lambda pid: True,
                                        terminate=lambda pid: levels.append("terminate"),
                                        kill=lambda pid: levels.append("kill"),
                                        wait_exit=lambda pid, timeout: False)
        session_module._reap(1234567, ops)
        self.assertEqual(levels, ["terminate", "kill"])


if __name__ == "__main__":
    unittest.main()
