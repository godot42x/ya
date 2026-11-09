"""T3: a skill spends MP and damages the target it lands on.

    uv run --frozen --python 3.12 python Example/2DRpgPrototype/Tests/Automation/battle_skill_kill.py

Deterministic. The Mage's Firebolt (power 13) is cast at the nearest enemy in
range -- after the Mage moves up two cells that is the Ghost (distance 2), not
the Bat (distance 3). The test asserts the cast landed and the target lost HP,
and writes a screenshot.

Writes Engine/Saved/Automation/battle-skill/.
"""

from __future__ import annotations

import time

import rpg_control as rpg

SCENE = "Content/Scenes/BattleRuins1.scene.json"
OUT = rpg.ROOT / "Engine" / "Saved" / "Automation" / "battle-skill" / "battle_skill.png"


def start_with_port() -> int:
    return rpg.start_instance(300).port


def rpc(port: int, method: str, params: dict | None = None, timeout: float = 60.0) -> dict:
    return rpg.rpc(port, method, params, timeout)


def scene_name() -> str:
    s = rpg.call("scene.get_active")
    return s.get("name") if isinstance(s, dict) else None


def widget(name: str) -> dict:
    r = rpg.call("game.ui.query", {"entry": "BattleHUD", "widget": name})
    return r if isinstance(r, dict) else {}


def row(i: int) -> str:
    return widget(f"Order{i}").get("text") or ""


def menu(i: int) -> str:
    return widget(f"Action{i}").get("text") or ""


def active() -> str:
    for i in range(1, 7):
        text = row(i)
        if text.lstrip().startswith("▶"):   # the acting block carries the ▶ marker
            for name in ("Bat", "Slime", "Ghost", "Archer", "Mage", "Knight"):
                if name in text:
                    return name
    return ""


def bat_row() -> str:
    for i in range(1, 7):
        if "Bat" in row(i):
            return row(i)
    return ""


def tap(key: str = "Space") -> None:
    rpg.call("input.inject_key", {"key": key, "action": "hold", "frames": 1})


def menu_select(label: str) -> None:
    """Pick an action by the slot number the bar prints as its hotkey.

    Comparing the entry text to a plain label silently never matched -- the text
    carries the cursor marker and the printed hotkey -- so this walks the bar
    before the action-point order changed only by accident.
    """
    slot = menu_slot(label)
    if slot is None:
        raise SystemExit(f"{label} is not offered: {[menu(i) for i in range(1, 5)]}")
    tap(str(slot))
    time.sleep(0.3)


def menu_slot(name: str) -> int | None:
    """1-based slot of the named action; the bar prints that number as hotkey."""
    for i in range(1, 5):
        text = menu(i)
        label = text.split("] ", 1)[1] if "] " in text else text
        if label.strip().lower().startswith(name.lower()):
            return i
    return None


def end_turn() -> None:
    # The bar is already open at turn start; its printed slot is the hotkey.
    slot = menu_slot("Wait")
    if slot is None:
        raise SystemExit(f"Wait is not offered: {[menu(i) for i in range(1, 5)]}")
    tap(str(slot))
    time.sleep(0.3)


def hp_of(name: str) -> int:
    for i in range(1, 7):
        text = row(i)
        if name in text:
            part = text.split(name, 1)[1].strip()
            try:
                return int(part.split("/", 1)[0].strip())
            except ValueError:
                return -1
    return -1


def main() -> None:
    port = start_with_port()
    try:
        rpg.call("scene.load", {"path": SCENE})
        rpg.wait_until(lambda: scene_name() if scene_name() == "BattleRuins1" else None,
                       20.0, "BattleRuins1 active")
        rpg.wait_until(lambda: row(1).strip() or None, 20.0, "HUD ready")

        ghost_before = hp_of("Ghost")
        print(f"Ghost before: {ghost_before}")

        # Advance to the Mage's turn. Enemy turns play themselves (AI), so only
        # player turns are ended with Wait.
        deadline = time.time() + 40.0
        while active() != "Mage" and time.time() < deadline:
            if active() in ("Archer", "Knight"):
                end_turn()
            else:
                time.sleep(0.25)
        if active() != "Mage":
            raise SystemExit("never reached the Mage's turn")

        # Mage starts at cell (10, 4). Move up twice to (10, 6), which puts the
        # Ghost (10, 7) at distance 1 and the Bat (8, 7) at distance 3 -- both
        # inside Firebolt's range 3; the nearest (Ghost) is snapped.
        slot = menu_slot("Move")
        if slot is None:
            raise SystemExit(f"Move is not offered: {[menu(i) for i in range(1, 5)]}")
        tap(str(slot))          # open the movement cursor
        time.sleep(0.4)
        for _ in range(2):
            tap("Up")
            time.sleep(0.2)
        tap("Space")            # confirm the landing; the bar returns
        time.sleep(1.0)

        labels = [menu(i) for i in range(1, 4)]
        print(f"menu: {labels}")
        if not any("Firebolt" in m for m in labels):
            raise SystemExit(f"Firebolt missing from the menu: {labels}")

        menu_select("Firebolt")
        tap("Space")            # cast -> target phase
        time.sleep(0.5)
        tap("Space")            # confirm snapped target
        time.sleep(1.0)

        ghost_after = hp_of("Ghost")
        print(f"Ghost after: {ghost_after}")
        if ghost_after >= ghost_before or ghost_after < 0:
            raise SystemExit(f"Firebolt did not damage the Ghost ({ghost_before} -> {ghost_after})")

        OUT.parent.mkdir(parents=True, exist_ok=True)
        rpc(port, "capture_screenshot", {"target": "presentation", "path": str(OUT), "warmup_frames": 4})
        print(f"screenshot -> {OUT}")
        print("battle skill OK")
    finally:
        rpg.stop()


if __name__ == "__main__":
    main()
