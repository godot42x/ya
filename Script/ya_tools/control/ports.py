"""Control-port allocation for anything that needs its own automation port.

An isolated automation run needs its own automation control port. A fixed default
makes two agents (or two worktrees) collide on the same port, which surfaces as a
confusing "engine closed the automation connection" instead of "port in use", so
callers leave the port unset and allocate one here.

`pick` is deliberately not a reservation: the port is released before the engine
binds it. The engine's instance record (see `select`) is the authority on which port
is actually in use, so a lost race shows up as a failed startup rather than as a
silent connection to another agent's process.
"""

from __future__ import annotations

import socket


def free_tcp_port() -> int:
    """A currently free loopback port. Nothing holds it after this returns."""
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as sock:
        sock.bind(("127.0.0.1", 0))
        return int(sock.getsockname()[1])


def pick(requested: int | None) -> int:
    """An explicit port wins; otherwise allocate a currently free one."""
    return int(requested) if requested else free_tcp_port()
