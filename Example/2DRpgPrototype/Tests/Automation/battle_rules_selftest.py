"""The hazard and deadline rules, without a battle.

Loads FxScene, whose BattleRulesSelfTest controller runs the rules once and logs
one line per check. They decide damage and defeat, so asserting them by playing a
battle would be a coin flip on who happens to stand where.
"""

from __future__ import annotations

import time

import rpg_control as rpg
from selftest_results import parse_selftest_results

SCENE = "Content/Scenes/FxScene.scene.json"

# Keep in sync with BattleRulesSelfTest.lua report() calls.
EXPECTED_TAGS = frozenset({
    "cellset_marks_both",
    "cellset_ignores_empty",
    "finds_units_on_hazard",
    "skips_the_safe_cell",
    "skips_the_dead",
    "no_deadline_never_expires",
    "before_the_round",
    "after_the_round",
    "not_lost_while_enemy_alive",
    "won_just_in_time",
    "diamond_is_four",
    "square_is_eight",
    "line_is_eight",
    "shape_never_includes_origin",
    "aims_at_the_nearest",
    "aims_at_the_weakest",
    "aims_at_the_strongest",
    "never_aims_at_its_own_team",
    "ai_defaults_to_nearest",
    "ai_follows_the_profile",
    "ai_can_refuse_to_move",
})


def scene_name() -> str:
    try:
        result = rpg.call("scene.get_active")
    except Exception:
        return ""
    return result.get("name") if isinstance(result, dict) else ""


def main() -> None:
    log = rpg.start(lifetime=120)
    try:
        rpg.call("scene.load", {"path": SCENE})
        rpg.wait_until(lambda: True if scene_name() == "FxScene" else None, 20.0, "FxScene active")
        time.sleep(1.5)
    finally:
        rpg.stop()

    text = log.read_text(encoding="utf-8", errors="ignore") if log and log.exists() else ""
    try:
        checks = parse_selftest_results(text, "BattleRulesSelfTest", EXPECTED_TAGS)
    except ValueError as exc:
        raise SystemExit(str(exc)) from exc
    print(f"battle rules OK ({len(checks)} checks passed)")


if __name__ == "__main__":
    main()
