"""Port allocation: the value has to be bindable, and an explicit request wins."""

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

    def test_pick_without_a_request_allocates(self):
        self.assertGreater(ports.pick(None), 0)

    def test_pick_with_a_request_uses_it(self):
        self.assertEqual(ports.pick(8123), 8123)


if __name__ == "__main__":
    unittest.main()
