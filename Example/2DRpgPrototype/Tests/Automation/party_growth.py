"""G1: progression -- the party growth rules, exercised in a running game.

    uv run --frozen --python 3.12 python Example/2DRpgPrototype/Tests/Automation/party_growth.py

Loads FxScene whose PartySelfTest controller runs the Party.lua contract once
and logs one line per check. The test reads those lines and fails on any FAIL.
Driving a full battle to a level-up is covered by progression.py; this pins the
growth math itself, which is what G1 is.
"""

from __future__ import annotations

import time
from pathlib import Path

import rpg_control as rpg
from selftest_results import parse_selftest_results

SCENE = "Content/Scenes/FxScene.scene.json"

# Keep in sync with PartySelfTest.lua report() calls.
EXPECTED_TAGS = frozenset({
    "base_maxHp",
    "base_level",
    "level_up_once",
    "level2_maxHp",
    "hp_clamped",
    "roster_in_persist",
})


def start_with_port() -> tuple[int, Path]:
    session = rpg.start_instance(120)
    return session.port, session.log_path


def scene_name() -> str:
    try:
        s = rpg.call("scene.get_active")
    except SystemExit:
        return ""
    return s.get("name") if isinstance(s, dict) else ""


def main() -> None:
    port, log = start_with_port()
    try:
        rpg.call("scene.load", {"path": SCENE})
        rpg.wait_until(lambda: True if scene_name() == "FxScene" else None, 20.0, "FxScene active")
        time.sleep(1.5)
    finally:
        rpg.stop()

    text = log.read_text(encoding="utf-8", errors="ignore") if log and log.exists() else ""
    lines = [line.strip() for line in text.splitlines() if "PartySelfTest" in line]
    print("PartySelfTest lines:")
    for line in lines:
        print("  ", line.split("PartySelfTest", 1)[1].strip() if "PartySelfTest" in line else line)

    try:
        checks = parse_selftest_results(text, "PartySelfTest", EXPECTED_TAGS)
    except ValueError as exc:
        raise SystemExit(str(exc)) from exc
    print(f"party growth OK ({len(checks)} checks passed)")


if __name__ == "__main__":
    main()
