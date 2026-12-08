"""Transport tests for the shared control client.

Run from the Script directory so `ya_tools` is the package the launcher uses:

    cd Script && uv run --python 3.12 python -m unittest discover -t . -s ya_tools/control

Each case starts a real loopback listener and speaks the engine's wire protocol to it.
That is the whole point: framing, EOF, timeout and error semantics are properties of
the bytes on the socket, and a mock of `socket` would only test the mock.
"""

from __future__ import annotations

import json
import socket
import sys
import threading
import time
import unittest

from . import rpc as rpc_module
from .ports import free_tcp_port


class FakeEngine:
    """A loopback server that runs `behaviour(request, connection)` per connection."""

    def __init__(self, behaviour):
        self.behaviour = behaviour
        self.requests = []
        self._listener = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self._listener.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self._listener.bind(("127.0.0.1", 0))
        self._listener.listen(8)
        self.port = int(self._listener.getsockname()[1])
        self._stop = threading.Event()
        self._thread = threading.Thread(target=self._serve, daemon=True)

    def _serve(self):
        while not self._stop.is_set():
            try:
                connection, _address = self._listener.accept()
            except OSError:
                return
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
                self.requests.append(request)
                self.behaviour(request, connection)

    def __enter__(self):
        self._thread.start()
        return self

    def __exit__(self, exc_type, exc, traceback):
        self._stop.set()
        self._listener.close()
        self._thread.join(timeout=2.0)


def answer(connection, payload: bytes):
    connection.sendall(payload)


def reply_ok(result, connection):
    answer(connection, (json.dumps({"id": 1, "ok": True, "result": result}) + "\n").encode("utf-8"))


class FramingTest(unittest.TestCase):
    def test_reply_split_across_packets_is_reassembled(self):
        body = json.dumps({"id": 1, "ok": True, "result": {"scene": "Camp"}}) + "\n"

        def behaviour(_request, connection):
            for start in range(0, len(body), 7):
                connection.sendall(body[start:start + 7].encode("utf-8"))
                time.sleep(0.002)

        with FakeEngine(behaviour) as engine:
            client = rpc_module.RpcClient(engine.port)
            self.assertEqual(client.method("scene.get_active"), {"scene": "Camp"})

    def test_eof_before_any_reply_says_the_connection_closed(self):
        with FakeEngine(lambda _request, connection: None) as engine:
            with self.assertRaises(rpc_module.RpcError) as caught:
                rpc_module.RpcClient(engine.port).method("ping")
        self.assertIn("without a reply", str(caught.exception))
        self.assertEqual(caught.exception.method, "ping")

    def test_eof_mid_reply_says_the_reply_was_partial(self):
        def behaviour(_request, connection):
            connection.sendall(b'{"id": 1, "ok": true, "res')

        with FakeEngine(behaviour) as engine:
            with self.assertRaises(rpc_module.RpcError) as caught:
                rpc_module.RpcClient(engine.port).method("ping")
        self.assertIn("mid-reply", str(caught.exception))

    def test_a_reply_that_is_not_json_is_reported_as_such(self):
        with FakeEngine(lambda _request, connection: answer(connection, b"not json\n")) as engine:
            with self.assertRaises(rpc_module.RpcError) as caught:
                rpc_module.RpcClient(engine.port).method("ping")
        self.assertIn("not JSON", str(caught.exception))

    def test_a_silent_engine_times_out_with_its_own_type(self):
        def behaviour(_request, connection):
            time.sleep(1.5)

        with FakeEngine(behaviour) as engine:
            client = rpc_module.RpcClient(engine.port, timeout=0.2)
            started = time.monotonic()
            with self.assertRaises(rpc_module.RpcTimeout) as caught:
                client.method("slow_call")
            self.assertLess(time.monotonic() - started, 1.2)
        self.assertIsInstance(caught.exception, rpc_module.RpcError)
        self.assertIn("no answer within 0.2s", str(caught.exception))

    def test_a_peer_that_trickles_bytes_cannot_extend_the_deadline(self):
        # Every gap is shorter than the socket timeout, so a timeout that resets per
        # recv would never fire and the request would run until the reply finished.
        # The deadline is one instant for the whole request, which is what this pins.
        body = json.dumps({"id": 1, "ok": True, "result": {}}) + "\n"

        def behaviour(_request, connection):
            for byte in body.encode("utf-8"):
                try:
                    connection.sendall(bytes([byte]))
                except (BrokenPipeError, ConnectionResetError):
                    break  # The client deliberately closes when the total deadline expires.
                time.sleep(0.05)

        with FakeEngine(behaviour) as engine:
            client = rpc_module.RpcClient(engine.port, timeout=0.3)
            started = time.monotonic()
            with self.assertRaises(rpc_module.RpcTimeout) as caught:
                client.method("trickle")
            elapsed = time.monotonic() - started
        self.assertLess(elapsed, 0.9, f"the request outlived its deadline ({elapsed:.2f}s)")
        self.assertIn("deadline reached", str(caught.exception))

    def test_nothing_listening_is_not_a_timeout(self):
        port = free_tcp_port()  # bound and released: nothing listens there
        with self.assertRaises(rpc_module.RpcError) as caught:
            rpc_module.RpcClient(port, timeout=0.5).method("ping")
        if sys.platform == "win32":
            # This host answers a closed loopback port with a connect TIMEOUT, not ECONNREFUSED
            # (a bound-but-listening socket is not required to be refused either). The client
            # cannot tell that apart from a peer that never replied, so only the endpoint and
            # the deadline are assertable here.
            self.assertIn(str(port), str(caught.exception))
            return
        self.assertNotIsInstance(caught.exception, rpc_module.RpcTimeout)
        self.assertIn("nothing is listening", str(caught.exception))

    def test_a_client_without_a_port_refuses_to_exist(self):
        with self.assertRaises(ValueError):
            rpc_module.RpcClient(0)


class EnvelopeTest(unittest.TestCase):
    def test_an_error_envelope_raises_the_engines_own_message(self):
        def behaviour(request, connection):
            answer(connection, (json.dumps({"id": 1, "ok": False,
                                           "error": "unknown method: honorary"}) + "\n").encode())

        with FakeEngine(behaviour) as engine:
            with self.assertRaises(rpc_module.RpcError) as caught:
                rpc_module.RpcClient(engine.port).method("honorary")
        self.assertIn("unknown method", str(caught.exception))

    def test_request_hands_back_the_whole_envelope(self):
        with FakeEngine(lambda _request, connection: reply_ok({"a": 1}, connection)) as engine:
            envelope = rpc_module.RpcClient(engine.port).request("anything")
        self.assertTrue(envelope["ok"])
        self.assertEqual(envelope["result"], {"a": 1})

    def test_result_values_keep_their_json_type(self):
        cases = [("scalar", 7, 7), ("list", [1, 2], [1, 2]), ("null", None, None),
                 ("empty", {}, {}), ("string", "text", "text")]
        for label, payload, expected in cases:
            with self.subTest(label):
                with FakeEngine(
                        lambda _request, connection, payload=payload: reply_ok(payload, connection)) as engine:
                    self.assertEqual(rpc_module.RpcClient(engine.port).method("m"), expected)


class NamespaceTest(unittest.TestCase):
    def test_a_command_rides_invoke_and_unwraps_one_nesting(self):
        def behaviour(_request, connection):
            reply_ok({"result": [{"id": 1, "name": "Player"}]}, connection)

        with FakeEngine(behaviour) as engine:
            client = rpc_module.RpcClient(engine.port)
            entities = client.command("entity.list")
            self.assertEqual(entities, [{"id": 1, "name": "Player"}])
            self.assertEqual(engine.requests[0]["method"], "invoke")
            self.assertEqual(engine.requests[0]["params"], {"name": "entity.list", "args": {}})

    def test_a_command_keeps_a_plain_dict_result(self):
        with FakeEngine(lambda _request, connection: reply_ok({"name": "Camp"}, connection)) as engine:
            self.assertEqual(rpc_module.RpcClient(engine.port).command("scene.get_active"),
                             {"name": "Camp"})

    def test_a_native_method_is_never_sent_as_a_command(self):
        with FakeEngine(lambda _request, connection: reply_ok({"path": "x.png"}, connection)) as engine:
            client = rpc_module.RpcClient(engine.port)
            client.method("capture_screenshot", {"path": "x.png"})
            client.command("capture_screenshot", {"path": "x.png"})
            self.assertEqual([request["method"] for request in engine.requests],
                             ["capture_screenshot", "invoke"])

    def test_eval_js_unwraps_its_result(self):
        with FakeEngine(lambda _request, connection: reply_ok({"result": 2}, connection)) as engine:
            self.assertEqual(rpc_module.RpcClient(engine.port).eval_js("1 + 1"), 2)

    def test_list_commands_keeps_only_command_objects(self):
        def behaviour(_request, connection):
            reply_ok({"commands": [{"name": "scene.load"}, "junk", {"doc": "no name"}]}, connection)

        with FakeEngine(behaviour) as engine:
            commands = rpc_module.RpcClient(engine.port).list_commands()
        self.assertEqual(commands, [{"name": "scene.load"}, {"doc": "no name"}])

    def test_wait_for_timeout_can_be_overridden_per_call(self):
        def behaviour(_request, connection):
            time.sleep(1.0)

        with FakeEngine(behaviour) as engine:
            client = rpc_module.RpcClient(engine.port, timeout=5.0)
            with self.assertRaises(rpc_module.RpcTimeout):
                client.method("slow", timeout=0.15)


if __name__ == "__main__":
    unittest.main()
