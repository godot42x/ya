"""T3: combat resolves -- move, open the action menu, attack, and the target
loses HP; a defeated unit leaves the board.

    uv run --frozen --python 3.12 python Example/2DRpgPrototype/Tests/Automation/battle_combat.py

Deterministic: the first unit to act is the Bat (spd 14, enemy). The test
drives the *player's* fastest unit instead by waiting for its turn, so the
assertion is about a player action reducing enemy HP.

Writes a screenshot to Engine/Saved/Automation/battle-combat/.
"""

from __future__ import annotations

import re
import time

import rpg_control as rpg

SCENE = "Content/Scenes/BattleRuins1.scene.json"
OUT = rpg.ROOT / "Engine" / "Saved" / "Automation" / "battle-combat" / "battle_combat.png"
ORIGIN = (-8.0, -6.0)


def start_with_port() -> int:
    return rpg.start_instance(240).port


def rpc(port: int, method: str, params: dict | None = None, timeout: float = 60.0) -> dict:
    return rpg.rpc(port, method, params, timeout)


def scene_name() -> str:
    s = rpg.call("scene.get_active")
    return s.get("name") if isinstance(s, dict) else None


def hud_row(i: int) -> str:
    r = rpg.call("game.ui.query", {"entry": "BattleHUD", "widget": f"Order{i}"})
    return (r.get("text") or "") if isinstance(r, dict) else ""


def hud_menu(i: int) -> str:
    r = rpg.call("game.ui.query", {"entry": "BattleHUD", "widget": f"Action{i}"})
    return (r.get("text") or "") if isinstance(r, dict) else ""


def active_is(name: str) -> bool:
    for i in range(1, 7):
        text = hud_row(i)
        if text.lstrip().startswith("\u25b6") and name in text:
            return True
    return False


def unit_hp(name: str) -> int:
    """The unit's hp, read from its order chip in the screen HUD.

    UB3 moved the digits out of the world layer (it carries the name and the bar
    only), so the panel chip is the single place a number is printed:
    "Name  hp/maxHp". Returns -1 when the unit has no chip, 0 when it is down.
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


def tap(key: str = "Space") -> None:
    rpg.call("input.inject_key", {"key": key, "action": "hold", "frames": 1})


def wait_turn(name: str, timeout: float = 20.0) -> None:
    rpg.wait_until(lambda: True if active_is(name) else None, timeout, f"{name} turn")


def menu_slot(name: str) -> int | None:
    """1-based slot of the named action; the bar prints that number as hotkey.

    Move, attack, skill and wait are peers on the bar now, so a driver must read
    the slot instead of assuming an order.
    """
    for i in range(1, 5):
        text = hud_menu(i)
        label = text.split("] ", 1)[1] if "] " in text else text
        if label.strip().lower().startswith(name.lower()):
            return i
    return None


def end_turn_with_wait() -> None:
    """End the active unit's turn by picking Wait from the action menu.

    The unit starts in `select`; confirm-on-own-cell opens the menu, then we
    walk the highlight down to the last entry (Wait) and confirm.
    """
    # The action bar is already open at turn start; its printed number is the
    # hotkey, so pick Wait directly instead of walking the highlight.
    slot = menu_slot("Wait")
    if slot is None:
        raise SystemExit(f"Wait is not offered: {[hud_menu(i) for i in range(1, 5)]}")
    tap(str(slot))
    time.sleep(0.3)


def main() -> None:
    port = start_with_port()
    try:
        rpg.call("scene.load", {"path": SCENE})
        rpg.wait_until(lambda: scene_name() if scene_name() == "BattleRuins1" else None,
                       20.0, "BattleRuins1 active")

        # Wait for a player unit with a ranged attack to act: the Archer (spd 12)
        # is second, right after the Bat (spd 14, enemy). We let the enemy Bat
        # take its (AI-less: wait) turn, then act with the Archer.
        rpg.wait_until(lambda: hud_row(1).strip() != "" , 20.0, "HUD ready")

        # Advance to the Archer's turn. Enemy turns play themselves (AI);
        # only player turns are skipped with Wait.
        deadline = time.time() + 40.0
        while not active_is("Archer") and time.time() < deadline:
            if active_is("Mage") or active_is("Knight"):
                end_turn_with_wait()
            else:
                time.sleep(0.25)
        if not active_is("Archer"):
            raise SystemExit("never reached the Archer's turn")

        # The Archer starts at cell (8, 4); the enemies are on row 7. Move the
        # cursor up two cells to (8, 6) -- (8, 7) holds the Bat and cannot be
        # entered, so three presses would land on a blocked cell and read as
        # "stay". From (8, 6) the Bat is one cell away and is the snapped
        # target.
        enemy = "Bat"
        hp_before = entity_hp(enemy)
        print(f"{enemy} hp before: {hp_before}")

        slot = menu_slot("Move")
        if slot is None:
            raise SystemExit(f"Move is not offered: {[hud_menu(i) for i in range(1, 5)]}")
        tap(str(slot))          # open the movement cursor
        time.sleep(0.4)
        for _ in range(2):
            tap("Up")
            time.sleep(0.25)
        tap("Space")   # confirm the landing
        time.sleep(1.2)

        def menu_open():
            for i in range(1, 4):
                if "Attack" in hud_menu(i):
                    return True
            return None

        rpg.wait_until(menu_open, 5.0, "action menu open")
        print("menu:", [hud_menu(i) for i in range(1, 4)])

        slot = menu_slot("Attack")
        if slot is None:
            raise SystemExit(f"Attack is not offered: {[hud_menu(i) for i in range(1, 5)]}")
        tap(str(slot))   # pick Attack -> target phase
        time.sleep(0.5)
        tap("Space")   # confirm the snapped target -> hit
        time.sleep(1.0)

        hp_after = entity_hp(enemy)
        print(f"{enemy} hp after: {hp_after}")
        if hp_before <= 0 or hp_after < 0 or hp_after >= hp_before:
            raise SystemExit(f"attack did not reduce {enemy} hp ({hp_before} -> {hp_after})")

        OUT.parent.mkdir(parents=True, exist_ok=True)
        rpc(port, "capture_screenshot", {"target": "presentation", "path": str(OUT), "warmup_frames": 4})
        print(f"screenshot -> {OUT}")
        print("battle combat OK")
    finally:
        rpg.stop()


if __name__ == "__main__":
    main()
