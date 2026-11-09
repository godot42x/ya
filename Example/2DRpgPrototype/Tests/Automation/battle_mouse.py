"""Mouse-driven battle turn: hover moves the cursor, left click confirms,
the anchored popup menu answers clicks.

    uv run --frozen --python 3.12 python Example/2DRpgPrototype/Tests/Automation/battle_mouse.py

Loads BattleRuins1, waits for a player unit, then drives ONE attack entirely
with input.inject_mouse: hover the enemy's cell (the target phase snaps by
hover), click it. Verifies the popup menu opened (Action1 shows the attack
entry) and the enemy lost HP.
"""

from __future__ import annotations

import re
import time

import rpg_control as rpg

SCENE = "Content/Scenes/BattleRuins1.scene.json"
OUT = rpg.ROOT / "Engine" / "Saved" / "Automation" / "battle-mouse" / "battle_mouse.png"


def start_with_port() -> int:
    return rpg.start_instance(240).port


def rpc(port: int, method: str, params: dict | None = None, timeout: float = 60.0) -> dict:
    if method == "invoke":
        rpg.INTERACTIONS.append({"method": (params or {}).get("name"), "params": (params or {}).get("args", {})})
    return rpg.rpc(port, method, params, timeout)


def widget(name: str) -> dict:
    try:
        r = rpg.call("game.ui.query", {"entry": "BattleHUD", "widget": name})
    except SystemExit:
        return {}
    return r if isinstance(r, dict) else {}


def row(i: int) -> str:
    return widget(f"Order{i}").get("text") or ""


def menu(i: int) -> str:
    return widget(f"Action{i}").get("text") or ""


def active() -> str:
    for i in range(1, 7):
        text = row(i)
        if text.lstrip().startswith("\u25b6"):
            for name in ("Bat", "Slime", "Ghost", "Archer", "Mage", "Knight"):
                if name in text:
                    return name
    return ""


def unit_hp(name: str) -> int:
    """The unit's hp, read from its order chip in the screen HUD.

    The world layer carries the name and the bar only (UB3 moved the digits out),
    so the panel is the single place the number is printed: "Name  hp/maxHp".
    Returns -1 when the unit has no chip and 0 when the chip says it is down.
    """
    for index in range(1, 8):
        text = rpg.call("game.ui.query", {"entry": "BattleHUD",
                                     "widget": f"Order{index}"}).get("text") or ""
        if name not in text:
            continue
        match = re.search(r"(\d+)/(\d+)", text)
        if match:
            return int(match.group(1))
        if "(down)" in text:
            return 0
    return -1


def entity_hp(name: str) -> int:
    """Kept for call sites; the numbers live on the HUD order chips now."""
    return unit_hp(name)


def mouse_move(x: float, y: float, port: int) -> None:
    rpc(port, "invoke", {"name": "input.inject_mouse", "args": {"x": x, "y": y}})
    time.sleep(0.15)


def mouse_click(x: float, y: float, port: int) -> None:
    rpc(port, "invoke", {"name": "input.inject_mouse",
                         "args": {"x": x, "y": y, "button": "left", "action": "down"}})
    time.sleep(0.12)
    rpc(port, "invoke", {"name": "input.inject_mouse",
                         "args": {"x": x, "y": y, "button": "left", "action": "up"}})
    time.sleep(0.3)


def main() -> None:
    port = start_with_port()
    rpg.CONTROL_PORT = port
    rpg.notify("请勿操作鼠标/键盘", "battle_mouse 会移动系统指针，约 15 秒。")
    try:
        rpg.call("scene.load", {"path": SCENE})
        rpg.wait_until(lambda: row(1).strip() or None, 20.0, "HUD ready")

        # Wait for a player unit; the AI plays enemy turns by itself.
        deadline = time.time() + 60.0
        while active() not in ("Archer", "Mage", "Knight"):
            if time.time() > deadline:
                raise SystemExit(f"no player turn (active={active()!r})")
            time.sleep(0.3)
        unit = active()
        print(f"player turn: {unit}")

        # The active unit's own cell is the cursor's start; hover it to open
        # the menu. The window centre is over the board for this scene.
        # Find the unit's screen point from its world position through the
        # same transform the game uses: query the entity's transform and let
        # the HUD tell us nothing — instead we sweep: click the centre, and if
        # that did not open the menu, sweep a small grid until it does.
        # The action bar is open the moment the turn starts: Move, Attack and
        # Wait are peers, so reaching it no longer requires a board click.
        rpg.wait_until(
            lambda: True if any("Attack" in menu(i) for i in range(1, 5)) else None,
            5.0, "action bar open at turn start")
        labels = [menu(i).strip() for i in range(1, 5) if menu(i).strip()]
        print(f"action bar: {labels}")

        visible_menu = [menu(i).strip() for i in range(1, 5) if menu(i).strip()]
        for slot, label in enumerate(visible_menu, start=1):
            match = re.search(r"\[(\d+)\]", label)
            if not match or int(match.group(1)) != slot:
                raise SystemExit(f"menu hotkey/slot mismatch: Action{slot}={label!r}")

        marker = next((e for e in rpg.call("entity.list")
                       if isinstance(e, dict) and e.get("name") == "CursorMark"), None)
        if marker is None:
            raise SystemExit("menu cursor marker is missing")
        marker_comp = rpg.call("component.get", {"id": int(marker["id"]), "type": "Sprite2DComponent"})
        if not rpg._find_field(marker_comp, "bVisible"):
            raise SystemExit("menu cursor marker is not visible")
        unit_entity = next((e for e in rpg.call("entity.list")
                            if isinstance(e, dict) and e.get("name") == f"Unit{unit}"), None)
        if unit_entity is None:
            raise SystemExit(f"active unit entity missing: {unit}")
        unit_pos = rpg._find_field(rpg.call("component.get", {
            "id": int(unit_entity["id"]), "type": "TransformComponent"}), "_position")
        marker_pos = rpg._find_field(rpg.call("component.get", {
            "id": int(marker["id"]), "type": "TransformComponent"}), "_position")
        if not isinstance(unit_pos, list) or not isinstance(marker_pos, list) \
                or abs(float(unit_pos[0]) - float(marker_pos[0])) > 0.01 \
                or abs(float(unit_pos[1]) - float(marker_pos[1])) > 0.01:
            raise SystemExit(f"menu cursor is not anchored on {unit}: {marker_pos} != {unit_pos}")

        # Click the actual Attack button; no keyboard confirmation is allowed in
        # this mouse-only acceptance path.
        if not any("Move" in label for label in labels):
            raise SystemExit(f"Move is not offered beside Attack: {labels}")
        attack_slot = None
        for i in range(1, 5):
            text = menu(i)
            label = text.split("] ", 1)[1] if "] " in text else text
            if label.strip().lower().startswith("attack"):
                attack_slot = i
                break
        if attack_slot is None:
            raise SystemExit(f"Attack is not on the bar: {labels}")
        attack_rect = widget(f"ActionButton{attack_slot}")
        rpg.click_widget("BattleHUD", f"ActionButton{attack_slot}")
        print(f"Attack control clicked through pointer routing; button={attack_rect}")
        rpg.wait_until(
            lambda: True if (widget("Hint").get("text") or "").startswith("Click a red enemy cell") else None,
            3.0, "target phase after Attack click")
        cursor = widget("Hint")
        if not cursor.get("text"):
            raise SystemExit("target hint is empty")
        marker = next((e for e in rpg.call("entity.list")
                       if isinstance(e, dict) and e.get("name") == "CursorMark"), None)
        if marker is None:
            raise SystemExit("target cursor marker is missing")
        marker_comp = rpg.call("component.get", {"id": int(marker["id"]), "type": "Sprite2DComponent"})
        if not rpg._find_field(marker_comp, "bVisible"):
            raise SystemExit("target cursor marker is not visible")
        target_marker_pos = rpg._find_field(rpg.call("component.get", {
            "id": int(marker["id"]), "type": "TransformComponent"}), "_position")
        target_cells = []
        for enemy_name in ("Bat", "Slime", "Ghost"):
            enemy_entity = next((e for e in rpg.call("entity.list")
                                 if isinstance(e, dict) and e.get("name") == f"Enemy{enemy_name}"), None)
            if enemy_entity and entity_hp(enemy_name) > 0:
                enemy_pos = rpg._find_field(rpg.call("component.get", {
                    "id": int(enemy_entity["id"]), "type": "TransformComponent"}), "_position")
                target_cells.append(enemy_pos)
        visible_highlights = []
        for entity in rpg.call("entity.list"):
            if not isinstance(entity, dict) or entity.get("name") != "ReachHighlight":
                continue
            component = rpg.call("component.get", {
                "id": int(entity["id"]), "type": "Sprite2DComponent"})
            if rpg._find_field(component, "bVisible"):
                pos = rpg._find_field(rpg.call("component.get", {
                    "id": int(entity["id"]), "type": "TransformComponent"}), "_position")
                visible_highlights.append(pos)
        if not visible_highlights:
            raise SystemExit("target phase has no visible ReachHighlight sprites")
        if not isinstance(target_marker_pos, list) or not any(
                isinstance(highlight, list)
                and abs(float(highlight[0]) - float(target_marker_pos[0])) <= 0.01
                and abs(float(highlight[1]) - float(target_marker_pos[1])) <= 0.01
                for highlight in visible_highlights):
            raise SystemExit(
                f"target cursor has no matching visible cell highlight: "
                f"cursor={target_marker_pos}, highlights={visible_highlights}")
        if not isinstance(target_marker_pos, list) or not any(
                abs(float(target_marker_pos[0]) - float(pos[0])) <= 0.01
                and abs(float(target_marker_pos[1]) - float(pos[1])) <= 0.01
                for pos in target_cells):
            raise SystemExit(f"target cursor is not on a legal enemy cell: {target_marker_pos}")
        print(f"target cursor={target_marker_pos}; visible target cells={visible_highlights}")
        rpc(port, "capture_screenshot", {
            "target": "presentation",
            "path": "Engine/Saved/Automation/battle-mouse/target-phase.png",
            "warmup_frames": 4,
        })

        # Target selection snaps to the nearest legal enemy. The board camera is
        # orthographic and the gameplay API exposes the inverse used by Battle.lua;
        # click the enemy's projected world point.
        # The panel's forecast names the unit under the cursor and the exact damage
        # the pending attack would deal. damageAgainst has no RNG, so the hit must
        # match it to the point -- that is the assertion, not a screenshot.
        forecast = (widget("Forecast").get("text") or "").strip()
        match = re.search(r"-(\d+)\s*$", forecast)
        if not match:
            raise SystemExit(f"the panel shows no damage forecast: {forecast!r}")
        predicted = int(match.group(1))
        enemy = next((n for n in ("Bat", "Slime", "Ghost") if n in forecast), None)
        if not enemy:
            raise SystemExit(f"the forecast does not name a target: {forecast!r}")
        enemy_hp_before = entity_hp(enemy)
        if enemy_hp_before <= 0:
            raise SystemExit(f"the forecast targets a down unit: {forecast!r}")
        print(f"forecast: {forecast!r} -> -{predicted}")
        enemy_id = next((int(e["id"]) for e in rpg.call("entity.list")
                          if isinstance(e, dict) and e.get("name") == f"Enemy{enemy}"), None)
        if enemy_id is None:
            raise SystemExit(f"no entity for {enemy}")
        comp = rpg.call("component.get", {"id": enemy_id, "type": "TransformComponent"})
        position = rpg._find_field(comp, "_position")
        if not isinstance(position, list) or len(position) < 2:
            raise SystemExit(f"no position for {enemy}: {comp}")

        # The battle camera is authored at 64 presentation pixels per world
        # unit. Its observed plane origin is (480, 416), matching Battle.lua's
        # world.screenToWorld inverse used for mouseCell(). Convert the
        # presentation point back to the window space consumed by injection.
        screen_x = (480.0 + float(position[0]) * 64.0) * 1280.0 / 2048.0
        screen_y = (416.0 - float(position[1]) * 64.0) * 720.0 / 1536.0
        mouse_move(screen_x, screen_y, port)
        mouse_click(screen_x, screen_y, port)
        deadline = time.time() + 3.0
        hp_after = entity_hp(enemy)
        while time.time() < deadline and hp_after >= enemy_hp_before:
            time.sleep(0.1)
            hp_after = entity_hp(enemy)
        print(f"{enemy} hp {enemy_hp_before} -> {hp_after}")
        if hp_after < 0 or hp_after >= enemy_hp_before:
            raise SystemExit("attack through the menu did not land")
        if hp_after != enemy_hp_before - predicted:
            raise SystemExit(
                f"the forecast said -{predicted}, but hp went "
                f"{enemy_hp_before} -> {hp_after}")

        OUT.parent.mkdir(parents=True, exist_ok=True)
        rpc(port, "capture_screenshot", {"target": "presentation", "path": str(OUT), "warmup_frames": 4})
        print("battle mouse OK")
    except BaseException as error:
        rpg.capture_evidence("battle-mouse", "failure", {"BattleHUD": ["Hint", "ActionButton1", "Action1"]}, str(error))
        raise
    finally:
        rpg.stop()
        rpg.notify("battle_mouse 结束", "可以继续操作鼠标/键盘了。")


if __name__ == "__main__":
    main()
