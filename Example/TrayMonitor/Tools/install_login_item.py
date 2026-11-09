#!/usr/bin/env python3
"""Install (or remove) the per-user LaunchAgent that starts the tray monitor at login.

Opt-in on purpose: nothing here touches the login items unless you run it.

    uv run --python 3.12 python Example/TrayMonitor/Tools/install_login_item.py [install|remove]

This is a macOS concept (launchd), so on any other platform the script says so and
exits 0 without touching anything -- the shell version simply failed with a launchctl
error, which read like a broken install instead of "this platform has no launchd".
"""

from __future__ import annotations

import os
import shutil
import sys
from pathlib import Path
from ya_tools import launch  # the one place this tooling records a child process

ROOT = Path(__file__).resolve().parents[3]
APP = ROOT / "build" / "dist" / "TrayMonitor.app"
PLIST_NAME = "dev.ya.traymonitor.plist"
PLIST_SRC = APP / "Contents" / "Resources" / PLIST_NAME
LAUNCH_AGENTS = Path.home() / "Library" / "LaunchAgents"
PLIST_DST = LAUNCH_AGENTS / PLIST_NAME


def _launchctl(*args: str) -> int:
    return launch.run(["launchctl", *args], capture_output=True, text=True).returncode


def _domain() -> str:
    return f"gui/{os.getuid()}"


def install() -> int:
    if not PLIST_SRC.is_file():
        print("build the app first: uv run python Example/TrayMonitor/package.py --mode release",
              file=sys.stderr)
        return 1
    LAUNCH_AGENTS.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(PLIST_SRC, PLIST_DST)
    # bootout first: bootstrapping over a loaded agent fails, and the old one may be
    # from a previous build.
    _launchctl("bootout", _domain(), str(PLIST_DST))
    code = _launchctl("bootstrap", _domain(), str(PLIST_DST))
    if code != 0:
        print(f"launchctl bootstrap failed (exit {code})", file=sys.stderr)
        return code
    print(f"installed {PLIST_DST}")
    return 0


def remove() -> int:
    _launchctl("bootout", _domain(), str(PLIST_DST))
    PLIST_DST.unlink(missing_ok=True)
    print(f"removed {PLIST_DST}")
    return 0


def main(argv: list[str]) -> int:
    action = argv[0] if argv else "install"
    if action not in ("install", "remove"):
        print("usage: install_login_item.py [install|remove]", file=sys.stderr)
        return 2
    if sys.platform != "darwin":
        print(f"login items are a macOS (launchd) concept; nothing to do on {sys.platform}")
        return 0
    if not shutil.which("launchctl"):
        print("launchctl not found; this is not a launchd system", file=sys.stderr)
        return 1
    return install() if action == "install" else remove()


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))