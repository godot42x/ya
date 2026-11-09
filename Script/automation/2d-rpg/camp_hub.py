"""F1: the Camp hub loads, the player and Elder are placed, and a screenshot
proves the map (tiny_dungeon/tiny_town tiles) renders.

    uv run --python 3.12 python Script/automation/2d-rpg/camp_hub.py

Writes the screenshot to Engine/Saved/Automation/camp-hub/camp_hub.png.
"""

from __future__ import annotations

import rpg_control as rpg

OUT = rpg.ROOT / "Engine" / "Saved" / "Automation" / "camp-hub" / "camp_hub.png"


def scene_name() -> str:
    summary = rpg.call("scene.get_active")
    if not isinstance(summary, dict) or not isinstance(summary.get("name"), str):
        raise SystemExit(f"scene.get_active returned {summary!r}")
    return summary["name"]


def main() -> None:
    rpg.start()
    try:
        name = rpg.wait_until(lambda: scene_name() if scene_name() == "Camp" else None,
                              20.0, "Camp scene active")
        entity_id = rpg.player_id()
        position = rpg.player_position(entity_id)
        print(f"scene={name} player id={entity_id} at {position}")

        names = sorted(e["name"] for e in rpg.call("entity.list") if isinstance(e, dict))
        print("entities:", ", ".join(names))
        if "Elder" not in names:
            raise SystemExit("Elder is missing from the Camp scene")

        OUT.parent.mkdir(parents=True, exist_ok=True)
        rpg.call("capture_screenshot", {"target": "presentation", "path": str(OUT), "warmup_frames": 4}, raw=True)
        if not OUT.exists():
            raise SystemExit(f"screenshot not written: {OUT}")
        print(f"screenshot -> {OUT}")
        print("camp hub OK")
    finally:
        rpg.stop()


if __name__ == "__main__":
    main()
