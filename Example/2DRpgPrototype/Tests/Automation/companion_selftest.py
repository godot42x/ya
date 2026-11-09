"""G3: exercise the companion recruitment/deployment contract in a running game.

    uv run --frozen --python 3.12 python Example/2DRpgPrototype/Tests/Automation/companion_selftest.py

Loads FxScene whose CompanionSelfTest controller runs the Party.lua contract
once and logs one line per check. The test reads those lines and fails on any
FAIL. The real Camp -> BattleRuins1 path is covered by companion.py.
"""

from __future__ import annotations

import time
from pathlib import Path

import rpg_control as rpg
from selftest_results import parse_selftest_results

SCENE = "Content/Scenes/FxScene.scene.json"

# Keep in sync with CompanionSelfTest.lua report() calls.
EXPECTED_TAGS = frozenset({
    "not_recruited_before_join",
    "recruit_once",
    "not_deployed_by_default",
    "deploy_choice",
    "independent_mage_stats",
    "independent_growth",
    "bench_choice",
})


def start_with_port() -> tuple[int, Path]:
    session = rpg.start_instance(120)
    return session.port, session.log_path


def scene_name() -> str:
    try:
        summary = rpg.call("scene.get_active")
    except SystemExit:
        return ""
    return summary.get("name") if isinstance(summary, dict) else ""


def main() -> None:
    _port, log = start_with_port()
    try:
        rpg.call("scene.load", {"path": SCENE})
        rpg.wait_until(lambda: True if scene_name() == "FxScene" else None, 20.0,
                       "FxScene active")
        time.sleep(1.5)
    finally:
        rpg.stop()

    text = log.read_text(encoding="utf-8", errors="ignore") if log and log.exists() else ""
    lines = [line.strip() for line in text.splitlines() if "CompanionSelfTest" in line]
    print("CompanionSelfTest lines:")
    for line in lines:
        print("  ", line.split("CompanionSelfTest", 1)[1].strip())

    try:
        checks = parse_selftest_results(text, "CompanionSelfTest", EXPECTED_TAGS)
    except ValueError as exc:
        raise SystemExit(str(exc)) from exc
    print(f"companion model OK ({len(checks)} checks passed)")


if __name__ == "__main__":
    main()
