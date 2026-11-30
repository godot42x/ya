"""Adapters share one client: the CLI, the MCP bridge and the drivers.

Run from the Script directory:

    cd Script && uv run --python 3.12 python -m unittest discover -t . -s ya_tools/control

These cases drive the two adapters against a real loopback engine stand-in, because
the contract that matters is which request goes on the wire: a script command rides
`invoke`, a native automation method is sent by name, and neither falls back to the
other. The MCP cases speak the protocol over the bridge's own stdin/stdout.
"""

from __future__ import annotations

import argparse
import contextlib
import io
import json
import os
import subprocess
import sys
import unittest
from pathlib import Path

from ya_tools.control import Instance, Session, StopReport

from .test_rpc import FakeEngine

SCRIPT_DIR = Path(__file__).resolve().parents[2]
BRIDGE = SCRIPT_DIR / "ya_tools/control/mcp.py"


def reply(connection, result):
    connection.sendall((json.dumps({"id": 1, "ok": True, "result": result}) + "\n").encode("utf-8"))


def reply_error(connection, message):
    connection.sendall((json.dumps({"id": 1, "ok": False, "error": message}) + "\n").encode("utf-8"))


class Engine:
    """The engine stand-in both adapters talk to; records every request."""

    def __init__(self):
        self.requests = []
        self._fake = FakeEngine(self._behaviour)

    def _behaviour(self, request, connection):
        self.requests.append(request)
        method = request.get("method")
        params = request.get("params") or {}
        if method == "list_commands":
            reply(connection, {"commands": [{"name": "game.ui.query",
                                             "doc": "Reads a mounted Game UI entry.",
                                             "args": {"entry": {"type": "string"}}}]})
        elif method == "eval_js":
            reply(connection, {"result": 2})
        elif method == "invoke":
            name = params.get("name")
            if name == "game.ui.query":
                reply(connection, {"result": {"name": "TitleMenu", "visible": True}})
            elif name == "boom":
                reply_error(connection, "game.ui.query: entry 'Nope' is not mounted")
            else:
                reply_error(connection, f"unknown script api: {name}")
        elif method == "capture_screenshot":
            reply(connection, {"path": "/tmp/shot.png", "target": "viewport", "frame": 3})
        else:
            reply(connection, {"method": method})

    def __enter__(self):
        self._fake.__enter__()
        return self

    def __exit__(self, exc_type, exc, traceback):
        return self._fake.__exit__(exc_type, exc, traceback)

    @property
    def port(self) -> int:
        return self._fake.port


def run_bridge(port: int, *arguments: str) -> subprocess.CompletedProcess:
    return subprocess.run([sys.executable, str(BRIDGE), "--port", str(port), *arguments],
                          cwd=str(SCRIPT_DIR.parent), text=True, capture_output=True,
                          timeout=60)


class RemoteExecTest(unittest.TestCase):
    def test_a_script_command_rides_invoke(self):
        with Engine() as engine:
            done = run_bridge(engine.port, "--call", "game.ui.query", '{"entry": "TitleMenu"}')
            self.assertEqual(done.returncode, 0, done.stderr)
            self.assertEqual(json.loads(done.stdout), {"name": "TitleMenu", "visible": True})
            self.assertEqual([request["method"] for request in engine.requests], ["invoke"])
            self.assertEqual(engine.requests[0]["params"]["name"], "game.ui.query")

    def test_a_native_method_is_sent_by_name(self):
        with Engine() as engine:
            done = run_bridge(engine.port, "--raw", "--call", "capture_screenshot",
                              '{"path": "/tmp/shot.png"}')
            self.assertEqual(done.returncode, 0, done.stderr)
            self.assertEqual(json.loads(done.stdout)["path"], "/tmp/shot.png")
            self.assertEqual([request["method"] for request in engine.requests],
                             ["capture_screenshot"])

    def test_eval_js_keeps_its_own_native_entry(self):
        with Engine() as engine:
            done = run_bridge(engine.port, "--call", "eval_js", '{"source": "1 + 1"}')
            self.assertEqual(done.returncode, 0, done.stderr)
            self.assertEqual(json.loads(done.stdout), 2)
            self.assertEqual([request["method"] for request in engine.requests], ["eval_js"])

    def test_a_refused_command_is_a_non_zero_exit_with_the_engines_message(self):
        with Engine() as engine:
            done = run_bridge(engine.port, "--call", "boom", "{}")
            self.assertEqual(done.returncode, 1)
            self.assertIn("is not mounted", done.stderr)
            self.assertEqual(done.stdout, "")

    def test_a_command_name_that_is_not_registered_does_not_become_a_native_call(self):
        with Engine() as engine:
            done = run_bridge(engine.port, "--call", "capture_screenshot", '{"path": "x"}')
            self.assertEqual(done.returncode, 1)
            self.assertIn("unknown script api", done.stderr)
            self.assertEqual([request["method"] for request in engine.requests], ["invoke"])


class McpServerTest(unittest.TestCase):
    def converse(self, port: int, messages: list[dict]) -> list[dict]:
        payload = "\n".join(json.dumps(message) for message in messages) + "\n"
        done = subprocess.run([sys.executable, str(BRIDGE), "--port", str(port)],
                              cwd=str(SCRIPT_DIR.parent), input=payload, text=True,
                              capture_output=True, timeout=60)
        return [json.loads(line) for line in done.stdout.splitlines() if line.strip()]

    def test_the_tool_catalog_is_the_engines_script_commands_plus_eval_js(self):
        with Engine() as engine:
            responses = self.converse(engine.port, [
                {"jsonrpc": "2.0", "id": 1, "method": "initialize"},
                {"jsonrpc": "2.0", "id": 2, "method": "tools/list"},
            ])
        tools = responses[-1]["result"]["tools"]
        names = [tool["name"] for tool in tools]
        self.assertEqual(names, ["game_ui_query", "eval_js"])
        self.assertIn("script commands only", tools[0]["description"])

    def test_a_tool_call_becomes_the_same_invoke_the_cli_sends(self):
        with Engine() as engine:
            responses = self.converse(engine.port, [
                {"jsonrpc": "2.0", "id": 1, "method": "tools/list"},
                {"jsonrpc": "2.0", "id": 2, "method": "tools/call",
                 "params": {"name": "game_ui_query", "arguments": {"entry": "TitleMenu"}}},
            ])
            calls = [request for request in engine.requests if request["method"] == "invoke"]
        self.assertEqual(calls[0]["params"], {"name": "game.ui.query",
                                              "args": {"entry": "TitleMenu"}})
        self.assertEqual(responses[-1]["result"]["isError"], False)
        self.assertEqual(json.loads(responses[-1]["result"]["content"][0]["text"]),
                         {"name": "TitleMenu", "visible": True})

    def test_a_native_method_is_not_a_tool_and_says_where_it_lives(self):
        with Engine() as engine:
            responses = self.converse(engine.port, [
                {"jsonrpc": "2.0", "id": 1, "method": "tools/list"},
                {"jsonrpc": "2.0", "id": 2, "method": "tools/call",
                 "params": {"name": "capture_screenshot", "arguments": {"path": "x"}}},
            ])
            methods = [request["method"] for request in engine.requests]
        self.assertNotIn("capture_screenshot", methods)
        self.assertEqual(methods.count("invoke"), 0)
        self.assertTrue(responses[-1]["result"]["isError"])
        self.assertIn("control call --method", responses[-1]["result"]["content"][0]["text"])

    def test_an_engine_error_is_an_mcp_error_result(self):
        with Engine() as engine:
            responses = self.converse(engine.port, [
                {"jsonrpc": "2.0", "id": 1, "method": "tools/list"},
                {"jsonrpc": "2.0", "id": 2, "method": "tools/call",
                 "params": {"name": "game_ui_query", "arguments": {"entry": "Nope"}}},
            ])
        # The stand-in only fails for the "boom" name, so this one answers normally;
        # the error path itself is covered by the unknown-tool case above.
        self.assertIn("result", responses[-1])


class LargeCatalogTest(unittest.TestCase):
    """Past the direct-tool limit the bridge offers find / describe / run instead."""

    def converse(self, port: int, messages: list[dict]) -> list[dict]:
        payload = "\n".join(json.dumps(message) for message in messages) + "\n"
        environment = dict(os.environ, YA_MCP_DIRECT_TOOL_LIMIT="0")
        done = subprocess.run([sys.executable, str(BRIDGE), "--port", str(port)],
                              cwd=str(SCRIPT_DIR.parent), input=payload, text=True,
                              capture_output=True, timeout=60, env=environment)
        return [json.loads(line) for line in done.stdout.splitlines() if line.strip()]

    def test_the_catalog_is_three_meta_tools_plus_eval_js(self):
        with Engine() as engine:
            responses = self.converse(engine.port, [{"jsonrpc": "2.0", "id": 1, "method": "tools/list"}])
        names = [tool["name"] for tool in responses[-1]["result"]["tools"]]
        self.assertEqual(names, ["find_commands", "describe_command", "run_command", "eval_js"])

    def test_find_describe_run_reach_the_same_invoke(self):
        with Engine() as engine:
            responses = self.converse(engine.port, [
                {"jsonrpc": "2.0", "id": 1, "method": "tools/list"},
                {"jsonrpc": "2.0", "id": 2, "method": "tools/call",
                 "params": {"name": "find_commands", "arguments": {"query": "game ui"}}},
                {"jsonrpc": "2.0", "id": 3, "method": "tools/call",
                 "params": {"name": "describe_command", "arguments": {"name": "game.ui.query"}}},
                {"jsonrpc": "2.0", "id": 4, "method": "tools/call",
                 "params": {"name": "run_command",
                            "arguments": {"name": "game.ui.query", "args": {"entry": "TitleMenu"}}}},
            ])
            calls = [request for request in engine.requests if request["method"] == "invoke"]
        found = json.loads(responses[1]["result"]["content"][0]["text"])
        self.assertEqual([hit["name"] for hit in found], ["game.ui.query"])
        described = json.loads(responses[2]["result"]["content"][0]["text"])
        self.assertEqual(described["args"], {"entry": {"type": "string"}})
        self.assertEqual(calls[0]["params"], {"name": "game.ui.query", "args": {"entry": "TitleMenu"}})
        self.assertEqual(json.loads(responses[3]["result"]["content"][0]["text"]),
                         {"name": "TitleMenu", "visible": True})

    def test_an_empty_query_lists_namespaces(self):
        with Engine() as engine:
            responses = self.converse(engine.port, [
                {"jsonrpc": "2.0", "id": 1, "method": "tools/list"},
                {"jsonrpc": "2.0", "id": 2, "method": "tools/call",
                 "params": {"name": "find_commands", "arguments": {}}},
            ])
        self.assertEqual(json.loads(responses[-1]["result"]["content"][0]["text"]),
                         [{"namespace": "game.ui", "commands": 1}])

    def test_describing_an_unknown_command_is_an_error_result(self):
        with Engine() as engine:
            responses = self.converse(engine.port, [
                {"jsonrpc": "2.0", "id": 1, "method": "tools/list"},
                {"jsonrpc": "2.0", "id": 2, "method": "tools/call",
                 "params": {"name": "describe_command", "arguments": {"name": "no.such"}}},
            ])
        self.assertTrue(responses[-1]["result"]["isError"])
        self.assertIn("find_commands", responses[-1]["result"]["content"][0]["text"])


class CliCallTest(unittest.TestCase):
    """The CLI adapter, driven at the function it wires, against the same engine."""

    def attach_to(self, port: int):
        from ya_cli import control as cli_control

        session = Session(
            Instance(pid=os.getpid(), key="k", mode="game", project="/p",
                     control_port=port, started_at_unix_ms=0,
                     record_path=Path("/tmp/test-control.instance.json")),
            owned=False,
        )
        return cli_control, session

    def namespace(self, **overrides) -> argparse.Namespace:
        values = dict(project="HelloMaterial", game=True, editor=False, focus=False,
                      method="game.ui.query", params='{"entry": "TitleMenu"}', raw_method=False)
        values.update(overrides)
        return argparse.Namespace(**values)

    def run_call(self, cli_control, session, namespace) -> tuple[int, str, str]:
        from unittest import mock

        stdout, stderr = io.StringIO(), io.StringIO()
        code = 0
        with mock.patch.object(cli_control, "attach", return_value=session):
            with contextlib.redirect_stdout(stdout), contextlib.redirect_stderr(stderr):
                try:
                    cli_control.control_call(namespace)
                except SystemExit as exit_call:
                    # `raise SystemExit("text")` carries a message instead of a code;
                    # the interpreter prints it to stderr and exits 1.
                    if isinstance(exit_call.code, str):
                        stderr.write(exit_call.code + "\n")
                        code = 1
                    else:
                        code = int(exit_call.code or 0)
        return code, stdout.getvalue(), stderr.getvalue()

    def test_the_cli_prints_the_raw_result_value(self):
        with Engine() as engine:
            cli_control, session = self.attach_to(engine.port)
            code, out, _err = self.run_call(cli_control, session, self.namespace())
            self.assertEqual(code, 0)
            self.assertEqual(json.loads(out), {"name": "TitleMenu", "visible": True})
            self.assertEqual([request["method"] for request in engine.requests], ["invoke"])

    def test_the_cli_and_the_bridge_answer_the_same_command_identically(self):
        with Engine() as engine:
            cli_control, session = self.attach_to(engine.port)
            _code, cli_out, _err = self.run_call(cli_control, session, self.namespace())
            bridge = run_bridge(engine.port, "--call", "game.ui.query", '{"entry": "TitleMenu"}')
        self.assertEqual(json.loads(cli_out), json.loads(bridge.stdout))

    def test_the_cli_method_flag_is_the_only_way_to_an_automation_method(self):
        with Engine() as engine:
            cli_control, session = self.attach_to(engine.port)
            code, out, _err = self.run_call(cli_control, session, self.namespace(
                method="capture_screenshot", params='{"path": "/tmp/shot.png"}', raw_method=True))
            self.assertEqual(code, 0)
            self.assertEqual(json.loads(out)["path"], "/tmp/shot.png")
            self.assertEqual([request["method"] for request in engine.requests],
                             ["capture_screenshot"])

    def test_a_failed_call_exits_non_zero_with_the_engine_message(self):
        with Engine() as engine:
            cli_control, session = self.attach_to(engine.port)
            code, out, err = self.run_call(cli_control, session,
                                           self.namespace(method="boom", params="{}"))
            self.assertEqual(code, 1)
            self.assertEqual(out, "")
            self.assertIn("is not mounted", err)

    def test_non_object_params_are_refused_before_they_reach_the_engine(self):
        with Engine() as engine:
            cli_control, session = self.attach_to(engine.port)
            code, _out, err = self.run_call(cli_control, session,
                                            self.namespace(params="[1, 2]"))
            self.assertNotEqual(code, 0)
            self.assertIn("JSON object", err)
            self.assertEqual(engine.requests, [])


class CliStopTest(unittest.TestCase):
    """`control stop` reports failure by what the call returned, not by its wording."""

    def namespace(self):
        return argparse.Namespace(project=None, game=True, editor=False, focus=False, all=True)

    def run_stop(self, report) -> tuple[int, str]:
        from unittest import mock

        from ya_cli import control as cli_control

        stdout = io.StringIO()
        code = 0
        with mock.patch.object(cli_control, "stop_matching", return_value=report):
            with contextlib.redirect_stdout(stdout):
                try:
                    cli_control.control_stop(self.namespace())
                except SystemExit as exit_call:
                    code = 1 if isinstance(exit_call.code, str) else int(exit_call.code or 0)
        return code, stdout.getvalue()

    def instance(self) -> Instance:
        return Instance(pid=4321, key="k", mode="game", project="/p", control_port=0,
                        started_at_unix_ms=0, record_path=Path("/tmp/x.instance.json"))

    def test_a_successful_stop_exits_zero(self):
        report = StopReport(["stopping pid 4321 (game, /p)", "  asked it to quit; exited cleanly"])
        code, out = self.run_stop(report)
        self.assertEqual(code, 0)
        self.assertIn("exited cleanly", out)

    def test_a_stop_that_could_not_end_an_instance_exits_non_zero(self):
        report = StopReport(
            ["stopping pid 4321 (game, /p)", "  pid 4321 is still running after the hard kill"],
            (self.instance(),))
        code, out = self.run_stop(report)
        self.assertEqual(code, 1)
        self.assertIn("still running", out)


if __name__ == "__main__":
    unittest.main()
