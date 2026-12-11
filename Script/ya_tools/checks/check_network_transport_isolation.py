#!/usr/bin/env python3
"""Reject socket-library includes outside the Network module.

`Network/IConnection.h` is the seam: callers name a byte channel, and the transport
that needs asio lives in exactly one translation unit behind it
(`Framework/Network/TcpAsioConnection.cpp`). That isolation is what lets the control
plane, the scene layer or an app link a connection without learning a socket library.

The rule is easy to erode silently -- an `#include <asio.hpp>` added to a module that
already links the engine compiles everywhere, so nothing turns red until the dependency
has spread. This check asks the one question a tree scan can answer: does asio appear
anywhere under `Engine/Source` outside `Framework/Network/`?

A deliberate exception must say why on the offending line:

    #include <asio.hpp>  // network-transport-waiver: this TU is the transport seam

Usage:
    uv run --python 3.12 python -m ya_tools.checks.check_network_transport_isolation [--root <workspace>]
    uv run --python 3.12 python -m ya_tools.checks.check_network_transport_isolation --self-test
"""

from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

from ya_tools.paths import REPO_ROOT

SOURCE_ROOT = "Engine/Source"
SEAM_DIR = "Engine/Source/Framework/Network"
SUFFIXES = frozenset({".h", ".hpp", ".c", ".cc", ".cpp", ".mm", ".inl"})

#: The transport header(s) only the seam may name. A second backend lands as a second
#: include in the same TU (or a sibling TU under SEAM_DIR), not as an allowed caller.
TRANSPORT_INCLUDE = re.compile(r"^\s*#\s*include\s*[<\"](?P<header>asio[^>\"]*)[>\"]")
WAIVER = "network-transport-waiver:"


def scan_text(text: str, label: str, in_seam: bool) -> list[str]:
    if in_seam:
        return []
    findings: list[str] = []
    for lineno, line in enumerate(text.splitlines(), start=1):
        match = TRANSPORT_INCLUDE.match(line)
        if match is None:
            continue
        if WAIVER in line:
            continue
        findings.append(
            f"{label}:{lineno}: includes the socket library ({match.group('header')}) outside "
            f"{SEAM_DIR}; talk to Network/IConnection.h instead"
        )
    return findings


def scan_repository(root: Path) -> list[str]:
    findings: list[str] = []
    for path in sorted((root / SOURCE_ROOT).rglob("*")):
        if not path.is_file() or path.suffix not in SUFFIXES:
            continue
        relative = path.relative_to(root).as_posix()
        try:
            text = path.read_text(encoding="utf-8", errors="ignore")
        except OSError:
            continue
        findings.extend(scan_text(text, relative, relative.startswith(SEAM_DIR + "/")))
    return findings


def self_test() -> int:
    cases = [
        ("the seam TU carries the transport", "Engine/Source/Framework/Network/TcpAsioConnection.cpp",
         "#include <asio.hpp>\n", 0),
        ("a caller module must use the interface", "Engine/Source/Framework/App/Control/Server.cpp",
         "#include <asio.hpp>\n", 1),
        ("a private header outside the seam counts too", "Engine/Source/Framework/App/Control/Internal.h",
         "#include <asio/ip/tcp.hpp>\n", 1),
        ("prose mentioning the include is not an include", "Engine/Source/Framework/App/Control/Server.cpp",
         "// once included <asio.hpp> here\n", 0),
        ("a deliberate exception names its reason", "Engine/Source/Framework/App/Control/Server.cpp",
         '#include <asio.hpp>  // network-transport-waiver: this TU is the transport seam\n', 0),
        ("a sibling backend under the seam is allowed", "Engine/Source/Framework/Network/TcpRawConnection.cpp",
         "#include <asio.hpp>\n", 0),
    ]
    failures = 0
    for label, path, text, expected in cases:
        in_seam = path.startswith(SEAM_DIR + "/")
        found = len(scan_text(text, path, in_seam))
        if found != expected:
            failures += 1
            print(f"FAIL self-test {label}: expected {expected}, got {found}")
        else:
            print(f"ok   self-test {label}")
    return 1 if failures else 0


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", default=str(REPO_ROOT))
    parser.add_argument("--self-test", action="store_true")
    args = parser.parse_args()
    if args.self_test:
        return self_test()

    findings = scan_repository(Path(args.root))
    for finding in findings:
        print(finding)
    if findings:
        print(f"{len(findings)} socket-library include(s) outside {SEAM_DIR}")
        return 1
    print(f"the socket library stays inside {SEAM_DIR}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
