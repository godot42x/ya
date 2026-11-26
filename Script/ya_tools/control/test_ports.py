"""A free loopback port has to be bindable; the engine no longer allocates here."""

from __future__ import annotations

import socket
import unittest

from . import ports


class PortTest(unittest.TestCase):
    def test_an_allocated_port_is_bindable(self):
        port = ports.free_tcp_port()
        self.assertGreater(port, 0)
        with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as sock:
            sock.bind(("127.0.0.1", port))




if __name__ == "__main__":
    unittest.main()
