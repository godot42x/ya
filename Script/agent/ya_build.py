#!/usr/bin/env python3
"""Machine-aware build entry point (an adapter over `ya_tools.build.service`).

The build itself -- machine slot, -j budget, pinned project root, build proof -- lives in the
production package, because `./ya b/r/test/ci` must produce the SAME kind of build this entry
does. What is left here is the command-line shape: agent scripts and verifiers call
`Script/agent/ya_build.py <target...>` and that must keep working.

    Script/agent/ya_build.py ya-render-3d-test
    YA_BUILD_JOBS=4 Script/agent/ya_build.py ya-game-editor
    Script/ya_lock.py --kind machine status

Environment:
  YA_BUILD_JOBS         override the computed -j (no memory/swap sensing)
  YA_BUILD_MAX_JOBS     ceiling for the sensed -j, which still senses below it
  YA_BUILD_SLOTS        machine-wide slots (default 2)
  YA_BUILD_LINKJOBS     parallel link jobs (default 1: link steps are the memory spike)
  YA_BUILD_MAX_LOAD     wait while the load average is at or above this (default 8)
  YA_BUILD_MAX_WAIT     give up waiting after this many seconds (default 1800)
"""

from __future__ import annotations

import sys
from pathlib import Path

SCRIPT_DIR = Path(__file__).resolve().parent.parent
if str(SCRIPT_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPT_DIR))

from ya_tools.build import lease, service  # noqa: E402  (after sys.path: a script, not a package)


def main(argv: list[str]) -> int:
    if not argv:
        print("usage: ya_build.py <xmake build args...>   e.g. ya-render-3d-test", file=sys.stderr)
        return 64
    try:
        return service.build(argv)
    except lease.CheckoutOwnerError as error:
        # Same refusal as ./ya, same shape: the message, no traceback.
        print(str(error), file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
