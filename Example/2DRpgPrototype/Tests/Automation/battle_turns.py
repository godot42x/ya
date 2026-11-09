"""T1: the battle board collects every unit and orders them by speed.

    uv run --frozen --python 3.12 python Example/2DRpgPrototype/Tests/Automation/battle_turns.py

Boots the game with the BattleRuins1 scene as the active scene, reads the
BattleHUD initiative blocks (Order1..6) back through game.ui.query, and asserts the
roster plus its speed order. Turn advance is not asserted here -- that needs a
confirmed action, see battle_combat / battle_move. Writes a screenshot to
Engine/Saved/Automation/battle-turns/.
"""

from __future__ import annotations


import rpg_control as rpg

SCENE = "Content/Scenes/BattleRuins1.scene.json"
OUT = rpg.ROOT / "Engine" / "Saved" / "Automation" / "battle-turns" / "battle_turns.png"

# Speed order in the scene: Bat 14, Archer 12, Mage 10, Ghost 9, Knight 8, Slime 6.
EXPECTED_FIRST = "Bat"


def start_with_port() -> int:
    return rpg.start_instance(240).port


def rpc(port: int, method: str, params: dict | None = None, timeout: float = 60.0) -> dict:
    return rpg.rpc(port, method, params, timeout)


def scene_name() -> str:
    summary = rpg.call("scene.get_active")
    if not isinstance(summary, dict) or not isinstance(summary.get("name"), str):
        raise SystemExit(f"scene.get_active returned {summary!r}")
    return summary["name"]


def hud_row(i: int) -> str:
    result = rpg.call("game.ui.query", {"entry": "BattleHUD", "widget": f"Order{i}"})
    if not isinstance(result, dict):
        raise SystemExit(f"game.ui.query Order{i} returned {result!r}")
    return result.get("text") or "", bool(result.get("visible"))


def main() -> None:
    port = start_with_port()
    try:
        rpg.call("scene.load", {"path": SCENE})

        def scene_ready():
            return scene_name() if scene_name() == "BattleRuins1" else None

        rpg.wait_until(scene_ready, 20.0, "BattleRuins1 active")

        def hud_ready():
            text, visible = hud_row(1)
            return text if (visible and text.strip()) else None

        first = rpg.wait_until(hud_ready, 20.0, "turn HUD populated")
        print(f"first row: {first!r}")
        if EXPECTED_FIRST not in first:
            raise SystemExit(f"expected {EXPECTED_FIRST} to act first, got {first!r}")

        rows = []
        for i in range(1, 7):
            text, visible = hud_row(i)
            if visible and text.strip():
                rows.append(text.strip())
        print("turn order:")
        for r in rows:
            print("  ", r)
        if len(rows) != 6:
            raise SystemExit(f"expected 6 units on the bar, got {len(rows)}")

        # The roster order is the assertion (speed descending). Which row is
        # active is not fixed: enemy turns already play themselves via the AI.
        names = []
        for text, visible in (hud_row(i) for i in range(1, 7)):
            if not (visible and text.strip()):
                continue
            for name in ("Bat", "Archer", "Mage", "Ghost", "Knight", "Slime"):
                if name in text:
                    names.append(name)
                    break
        print(f"speed order: {names}")
        if names != ["Bat", "Archer", "Mage", "Ghost", "Knight", "Slime"]:
            raise SystemExit(f"unexpected speed order: {names}")

        OUT.parent.mkdir(parents=True, exist_ok=True)
        rpc(port, "capture_screenshot", {"target": "presentation", "path": str(OUT), "warmup_frames": 4})
        print(f"screenshot -> {OUT}")
        print("battle turns OK")
    finally:
        rpg.stop()


if __name__ == "__main__":
    main()
