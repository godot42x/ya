"""T2: reachable-range highlight and per-cell movement.

    uv run --python 3.12 python Script/automation/2d-rpg/battle_move.py

Enemy turns play themselves (AI), so this drives a *player* unit: it waits for
the Archer's turn, checks the reachable cells are highlighted, walks the cursor
one cell and confirms, and asserts the unit's Transform moved. Writes a
screenshot with the reachable cells highlighted.
"""

from __future__ import annotations

import time

import rpg_control as rpg

SCENE = "Content/Scenes/BattleRuins1.scene.json"
OUT = rpg.ROOT / "Engine" / "Saved" / "Automation" / "battle-move" / "battle_move.png"


def scene_name() -> str:
    s = rpg.call("scene.get_active")
    return s.get("name") if isinstance(s, dict) else None


def hud_row(i: int) -> str:
    return (rpg.call("ui.query", {"entry": "BattleHUD", "widget": f"Row{i}"}).get("text") or "")


def hud_menu(i: int) -> str:
    return (rpg.call("ui.query", {"entry": "BattleHUD", "widget": f"Action{i}"}).get("text") or "")


def active_name() -> str:
    for i in range(1, 7):
        text = hud_row(i)
        if text.lstrip().startswith(">"):
            for name in ("Bat", "Slime", "Ghost", "Archer", "Mage", "Knight"):
                if name in text:
                    return name
    return ""


def entity_id(name: str) -> int:
    for e in rpg.call("entity.list"):
        if isinstance(e, dict) and e.get("name") == name:
            return int(e["id"])
    raise SystemExit(f"no entity named {name}")


def position(entity: int) -> tuple[float, float]:
    comp = rpg.call("component.get", {"id": entity, "type": "TransformComponent"})
    pos = rpg._find_field(comp, "_position")
    return (float(pos[0]), float(pos[1]))


def visible_highlights() -> int:
    count = 0
    for e in rpg.call("entity.list"):
        if not isinstance(e, dict) or not str(e.get("name", "")).startswith("ReachHighlight"):
            continue
        comp = rpg.call("component.get", {"id": int(e["id"]), "type": "Sprite2DComponent"})
        if rpg._find_field(comp, "bVisible"):
            count += 1
    return count


def menu_label() -> str:
    return next((hud_menu(i).strip().lstrip("> ").strip() for i in range(1, 4)
                 if hud_menu(i).lstrip().startswith(">")), "") or ""


def wait_for_player_turn(name: str, timeout: float = 30.0) -> None:
    def ready():
        return True if active_name() == name else None

    rpg.wait_until(ready, timeout, f"{name}'s turn")


def main() -> None:
    rpg.start()
    try:
        rpg.call("scene.load", {"path": SCENE})
        rpg.wait_until(lambda: scene_name() if scene_name() == "BattleRuins1" else None,
                       20.0, "BattleRuins1 active")
        rpg.wait_until(lambda: hud_row(1).strip() or None, 20.0, "HUD ready")

        wait_for_player_turn("Archer")
        archer = entity_id("UnitArcher")
        start = position(archer)
        print(f"Archer start {start}")

        def highlighted():
            n = visible_highlights()
            return n if n > 0 else None

        n = rpg.wait_until(highlighted, 15.0, "reachable cells highlighted")
        print(f"reachable cells highlighted: {n}")
        if n < 2:
            raise SystemExit(f"expected several reachable cells, got {n}")

        OUT.parent.mkdir(parents=True, exist_ok=True)
        rpg.call("capture_screenshot", {"target": "presentation", "path": str(OUT), "warmup_frames": 4}, raw=True)
        print(f"screenshot with highlights -> {OUT}")

        # Walk the cursor left one cell and confirm: the unit steps there.
        import time
        rpg.call("input.inject_key", {"key": "Left", "action": "hold", "frames": 1})
        time.sleep(0.3)
        rpg.tap("Space")

        def moved():
            return position(archer) if position(archer) != start else None

        walked = rpg.wait_until(moved, 6.0, "Archer left its start cell")
        print(f"Archer walked {start} -> {walked}")
        if walked[0] >= start[0]:
            raise SystemExit(f"Archer moved the wrong way: {start} -> {walked}")
        print("battle move OK")
    finally:
        rpg.stop()


if __name__ == "__main__":
    main()
