"""T2: reachable-range highlight and per-cell movement.

    uv run --frozen --python 3.12 python Example/2DRpgPrototype/Tests/Automation/battle_move.py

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


def start_with_port() -> int:
    return rpg.start_instance(240).port


def rpc(port: int, method: str, params: dict | None = None, timeout: float = 60.0) -> dict:
    return rpg.rpc(port, method, params, timeout)


def scene_name() -> str:
    s = rpg.call("scene.get_active")
    return s.get("name") if isinstance(s, dict) else None


def hud_row(i: int) -> str:
    return (rpg.call("game.ui.query", {"entry": "BattleHUD", "widget": f"Order{i}"}).get("text") or "")


def hud_menu(i: int) -> str:
    return (rpg.call("game.ui.query", {"entry": "BattleHUD", "widget": f"Action{i}"}).get("text") or "")


def active_name() -> str:
    for i in range(1, 7):
        text = hud_row(i)
        if text.lstrip().startswith("▶"):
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


def cursor_marker() -> dict:
    for e in rpg.call("entity.list"):
        if isinstance(e, dict) and e.get("name") == "CursorMark":
            comp = rpg.call("component.get", {"id": int(e["id"]), "type": "Sprite2DComponent"})
            return {"entity": e, "visible": bool(rpg._find_field(comp, "bVisible")),
                    "position": position(int(e["id"]))}
    return {}


def tap(key: str) -> None:
    rpg.call("input.inject_key", {"key": key, "action": "down"})
    time.sleep(0.10)
    rpg.call("input.inject_key", {"key": key, "action": "up"})
    time.sleep(0.12)


def menu_label() -> str:
    return next((hud_menu(i).strip().lstrip("▶ ").strip() for i in range(1, 4)
                 if hud_menu(i).lstrip().startswith("▶")), "") or ""


def wait_for_player_turn(name: str, timeout: float = 30.0) -> None:
    """Reach `name`, ending earlier player turns instead of only observing."""
    deadline = time.time() + timeout
    while time.time() < deadline:
        current = active_name()
        if current == name:
            return
        if current in ("Mage", "Knight"):
            tap("Space")
            time.sleep(0.3)
            for _ in range(4):
                selected = ""
                for i in range(1, 4):
                    text = hud_menu(i)
                    if text.lstrip().startswith(">") or text.lstrip().startswith("▶"):
                        selected = text.strip().lstrip(">▶ ").strip()
                        break
                if selected == "Wait":
                    break
                rpg.tap("Right")
                time.sleep(0.15)
            tap("Space")
            time.sleep(0.3)
        else:
            time.sleep(0.25)
    raise SystemExit(f"timed out waiting for {name}'s turn; rows={[hud_row(i) for i in range(1, 7)]}")


def main() -> None:
    port = start_with_port()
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
        marker = rpg.wait_until(lambda: cursor_marker() if cursor_marker().get("visible") else None,
                                5.0, "cursor marker visible")
        print(f"cursor marker at {marker['position']}")

        OUT.parent.mkdir(parents=True, exist_ok=True)
        rpc(port, "capture_screenshot", {"target": "presentation", "path": str(OUT), "warmup_frames": 4})
        print(f"screenshot with highlights -> {OUT}")

        # Choose a two-cell destination toward the open row above Archer. The
        # cell above the unit is reachable; the enemy row is farther away and
        # is not a valid movement destination.
        # Choose a three-cell destination so the asynchronous movement phase is
        # observable even when the control RPC round-trip spans one cell step.
        for _ in range(3):
            rpg.call("input.inject_key", {"key": "Left", "action": "down"})
            time.sleep(0.10)
            rpg.call("input.inject_key", {"key": "Left", "action": "up"})
            time.sleep(0.12)
        moved_marker = cursor_marker()
        if not moved_marker.get("visible"):
            raise SystemExit("cursor marker disappeared after keyboard move")
        rpg.tap("Space")

        during_move = cursor_marker()
        if not during_move.get("visible"):
            raise SystemExit("destination marker disappeared during movement")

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
