"""F2: verify the real Campaign save/load path across a scene reload."""

from __future__ import annotations

import time
from pathlib import Path

import rpg_control as rpg
from save_fixture import isolated_campaign
from selftest_results import parse_selftest_results

SCENE = "Content/Scenes/CampaignSaveTest.scene.json"
EXPECTED_TAGS = frozenset({
    "save_requested",
    "save_restored",
    "campaign_state_round_tripped",
    "ready",
})


def scene_name() -> str:
    result = rpg.call("scene.get_active")
    return result.get("name", "") if isinstance(result, dict) else ""


def _run(save: Path) -> None:
    save.unlink(missing_ok=True)
    log = None
    rpg.stop()
    try:
        log = rpg.start(enter=False)
        rpg.call("scene.load", {"path": SCENE})
        rpg.wait_until(lambda: scene_name() == "CampaignSaveTest" or None,
                       20.0, "CampaignSaveTest active")
        # First update saves and queues load; the reloaded script emits the
        # restore checks. Leave enough frames for both scene lifecycles.
        time.sleep(2.0)
    finally:
        rpg.stop()

    text = log.read_text(encoding="utf-8", errors="ignore") if log and log.exists() else ""
    try:
        checks = parse_selftest_results(text, "CampaignSaveSelfTest", EXPECTED_TAGS)
    except ValueError as exc:
        raise SystemExit(str(exc)) from exc
    print(f"campaign save/resume OK ({len(checks)} checks passed)")
    save.unlink(missing_ok=True)


def main() -> None:
    with isolated_campaign() as save:
        _run(save)


if __name__ == "__main__":
    main()
