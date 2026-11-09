"""G4: the quest model, exercised in a running game.

    uv run --frozen --python 3.12 python Example/2DRpgPrototype/Tests/Automation/quest_selftest.py

Loads FxScene whose QuestSelfTest controller runs the Quests.lua contract once
and logs one line per check. The test reads those lines and fails on any FAIL.
It pins the model the battle calls into -- add/advance/complete, self-completion
when every objective is done, and a reward that is granted exactly once, landing
exp on the roster and coin in the bag.

The end-to-end path (accept at the Elder, clear the ruins, see the quest
complete) is covered by quest_advance.py.
"""

from __future__ import annotations

import time
from pathlib import Path

import rpg_control as rpg
from selftest_results import parse_selftest_results

SCENE = "Content/Scenes/FxScene.scene.json"

# Keep in sync with QuestSelfTest.lua report() calls.
EXPECTED_TAGS = frozenset({
    "add_creates_active",
    "objectives_start_zero",
    "add_is_idempotent",
    "victory_advances_to_target",
    "not_complete_until_all_done",
    "visit_advances",
    "completes_when_all_done",
    "reward_coin_in_bag",
    "reward_exp_on_roster",
    "second_complete_pays_nothing",
    "coin_unchanged_after_second",
    "level_unchanged_after_second",
    "completed_lists_quest",
    "active_excludes_completed",
    "requires_gates_accept",
    "requires_opens_after_prereq",
    "where_rejects_other_scene",
    "where_accepts_matching",
    "unknown_event_warns",
    "sync_keeps_progress",
    "validate_catalog_clean",
    "validate_catches_bad_def",
    "all_lists_unaccepted",
    "campaign_starts_at_pilot",
    "campaign_starts_quest",
    "campaign_advances_to_deeper",
    "campaign_gate_follows_route",
    "campaign_advances_to_core",
    "campaign_core_board",
    "campaign_reaches_ending",
    "campaign_flag_schema",
    "validate_campaign_clean",
    "validate_campaign_catches_bad_refs",
    "ready",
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
    lines = [line.strip() for line in text.splitlines() if "QuestSelfTest" in line]
    print("QuestSelfTest lines:")
    for line in lines:
        print("  ", line.split("QuestSelfTest", 1)[1].strip() if "QuestSelfTest" in line else line)

    try:
        checks = parse_selftest_results(text, "QuestSelfTest", EXPECTED_TAGS)
    except ValueError as exc:
        raise SystemExit(str(exc)) from exc
    print(f"quest model OK ({len(checks)} checks passed)")


if __name__ == "__main__":
    main()
