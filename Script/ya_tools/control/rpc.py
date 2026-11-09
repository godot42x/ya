"""The one client for the engine's automation control channel.

The engine side is `App/Control/AutomationControlServer`: line-delimited JSON over
TCP, one reply line per request line, one connection per call. That last part is a
protocol fact, not a style choice -- a peer is served synchronously, so a caller that
kept one socket open would hold the accept loop for as long as it lived.

Two namespaces live on that channel and they are not interchangeable:

* a **native automation method** (`capture_screenshot`, `set_editor_camera`,
  `quit`, `list_commands`, `eval_js`, `invoke`, ...) is dispatched by method name;
* a **registered script command** (`scene.load`, `game.ui.query`, `entity.list`, ...) is
  reached only through the native `invoke` method with `{"name", "args"}`.

Calling a command name as if it were a method answers `unknown method`, so
`method()` and `command()` are separate functions here and nothing falls back from
one to the other. A caller that picks the wrong one gets the engine's own error.

Result values are returned unchanged. `invoke`/`eval_js` nest the answer under one
`result` key on purpose (the envelope already has its own), so those two unwrap
exactly that one level and nothing else: a command returning a list still answers a
list, and one returning null still answers null. Coercing every reply to a dict is
how `entity.list` used to read as "no entities".
"""

from __future__ import annotations

import itertools
import json
import socket
import time

DEFAULT_HOST = "127.0.0.1"
DEFAULT_TIMEOUT_S = 30.0

# The engine answers one line at a time and can exceed a single 4096-byte read; the
# loop below accumulates until the newline arrives, so this is a throughput knob.
_RECV_CHUNK = 65536

_request_ids = itertools.count(1)


class RpcError(RuntimeError):
    """The channel failed, or the engine answered `ok: false`.

    `method` names what was being called, so a driver can prefix its own context
    without re-parsing the message.
    """

    def __init__(self, message: str, *, method: str | None = None):
        super().__init__(message)
        self.method = method


class RpcTimeout(RpcError):
    """No answer within the deadline. Kept distinct from a refusal: a slow method
    and a broken channel need different reactions, and callers do branch on it."""


def _read_line(sock: socket.socket, method: str, deadline: float, timeout: float) -> str:
    """Read one reply line, bounded by the request's single deadline.

    A socket timeout is per `recv`, so a peer that trickles bytes resets it on every
    chunk and keeps a "30 second" request alive forever. The deadline here is one
    monotonic instant for the whole request: each recv may only wait for what is LEFT
    of it. That is what makes the timeout a claim about the request, not about a chunk.
    """
    data = b""
    while b"\n" not in data:
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            raise RpcTimeout(f"{method}: no answer within {timeout:g}s (deadline reached)",
                             method=method)
        sock.settimeout(remaining)
        try:
            chunk = sock.recv(_RECV_CHUNK)
        except TimeoutError as exc:
            raise RpcTimeout(f"{method}: no answer within {timeout:g}s (deadline reached)",
                             method=method) from exc
        if not chunk:
            if data:
                raise RpcError(
                    f"{method}: the engine closed the connection mid-reply "
                    f"({len(data)} bytes without a newline)", method=method)
            raise RpcError(f"{method}: the engine closed the automation connection "
                           f"without a reply", method=method)
        data += chunk
    line = data.split(b"\n", 1)[0]
    text = line.decode("utf-8", errors="replace").strip()
    if not text:
        raise RpcError(f"{method}: the engine answered an empty line", method=method)
    return text


def exchange(host: str, port: int, method: str, params: dict | None = None,
             timeout: float = DEFAULT_TIMEOUT_S) -> dict:
    """One request, one reply: the transport under every call in this package."""
    if not port:
        raise RpcError(f"{method}: no automation control port to talk to", method=method)

    document = {"id": next(_request_ids), "method": method, "params": params or {}}
    payload = (json.dumps(document) + "\n").encode("utf-8")

    # One deadline covers connecting, writing and reading the whole reply.
    deadline = time.monotonic() + timeout

    try:
        with socket.create_connection((host, port), timeout=timeout) as sock:
            sock.sendall(payload)
            text = _read_line(sock, method, deadline, timeout)
    except RpcTimeout:
        raise
    except TimeoutError as exc:  # a connect that never completed
        raise RpcTimeout(f"{method}: no answer within {timeout:g}s from {host}:{port}",
                         method=method) from exc
    except ConnectionRefusedError as exc:
        raise RpcError(f"{method}: nothing is listening on {host}:{port}", method=method) from exc
    except OSError as exc:
        raise RpcError(f"{method}: {host}:{port} failed: {exc}", method=method) from exc

    try:
        reply = json.loads(text)
    except ValueError as exc:
        raise RpcError(f"{method}: the reply was not JSON: {text[:160]!r}", method=method) from exc
    if not isinstance(reply, dict):
        raise RpcError(f"{method}: the reply was not a JSON object: {text[:160]!r}",
                       method=method)
    return reply


def unwrap_nested(value):
    """Drop exactly one `{"result": ...}` layer, preserving every other JSON type."""
    if isinstance(value, dict) and set(value) == {"result"}:
        return value["result"]
    return value


class RpcClient:
    """A port and a default deadline; every call opens its own connection."""

    def __init__(self, port: int, *, host: str = DEFAULT_HOST, timeout: float = DEFAULT_TIMEOUT_S):
        if not port:
            raise ValueError("an automation RpcClient needs a control port (0 means 'not drivable')")
        self.port = int(port)
        self.host = host
        self.timeout = float(timeout)

    def __repr__(self) -> str:
        return f"RpcClient({self.host}:{self.port})"

    @property
    def address(self) -> str:
        return f"{self.host}:{self.port}"

    def _timeout(self, timeout: float | None) -> float:
        return self.timeout if timeout is None else float(timeout)

    def request(self, method: str, params: dict | None = None,
                timeout: float | None = None) -> dict:
        """The whole envelope (`{"id", "ok", "result"}`), for callers that assert on
        `ok` themselves."""
        reply = exchange(self.host, self.port, method, params, self._timeout(timeout))
        if not reply.get("ok"):
            raise RpcError(reply.get("error") or f"{method}: the engine answered without ok",
                           method=method)
        return reply

    def method(self, name: str, params: dict | None = None, timeout: float | None = None):
        """A native automation method; its result value, unchanged."""
        return self.request(name, params, timeout).get("result")

    def command(self, name: str, args: dict | None = None, timeout: float | None = None):
        """A registered script command, through `invoke`; its result value."""
        reply = self.request("invoke", {"name": name, "args": args or {}}, timeout)
        return unwrap_nested(reply.get("result"))

    def eval_js(self, source: str, timeout: float | None = None):
        """Evaluate JavaScript inside the engine and return the last value."""
        return unwrap_nested(self.request("eval_js", {"source": source}, timeout).get("result"))

    def list_commands(self, timeout: float | None = None) -> list[dict]:
        """The registered script commands, as the engine describes them."""
        result = self.request("list_commands", None, timeout).get("result")
        commands = result.get("commands") if isinstance(result, dict) else None
        return [entry for entry in commands if isinstance(entry, dict)] if isinstance(commands, list) else []

    def quit(self, timeout: float | None = None) -> None:
        """Ask the engine to exit. The caller still has to observe the process end."""
        self.method("quit", None, 5.0 if timeout is None else timeout)


def connect(port: int, *, host: str = DEFAULT_HOST, timeout: float = DEFAULT_TIMEOUT_S) -> RpcClient:
    return RpcClient(port, host=host, timeout=timeout)
