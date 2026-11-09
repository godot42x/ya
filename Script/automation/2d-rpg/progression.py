"""G1: progression -- a battle victory grants exp and levels the party up.

    uv run --python 3.12 --with pillow python Script/automation/2d-rpg/progression.py

Loads BattleRuins1 and plays the player's turns as attack-everything until the
battle ends. On a victory the party gains exp; the test reads the level-up lines
the battle logs and requires both a victory and a member level-up. A loss or
unfinished fight fails acceptance. The roster lives in Persist across the fight.
"""

from __future__ import annotations

import time

import rpg_control as rpg

SCENE = "Content/Scenes/BattleRuins1.scene.json"
PLAYER_UNITS = ["Archer", "Mage", "Knight"]


# Use the existing HUD/action contract shared by the full-loop probe.
from camp_battle_loop import (active, in_menu, menu_label, menu_select,
                              outcome, row, scene_name, tap)


def play_player_turn() -> None:
    unit = active()
    print(f"player turn: {unit}; " + " | ".join(row(i) for i in range(1, 7)), flush=True)
    for _ in range(2):
        tap("Up")
        time.sleep(0.12)
    tap("Space")
    deadline = time.time() + 3.0
    while time.time() < deadline and not in_menu():
        time.sleep(0.1)
    if in_menu():
        menu_select("Attack")
        if menu_label() == "Attack":
            tap("Space")
            time.sleep(0.4)
            tap("Space")
            time.sleep(0.5)
        if in_menu() and active() == unit:
            menu_select("Wait")
            tap("Space")
            time.sleep(0.3)


def main() -> None:
    log = rpg.start()
    try:
        rpg.call("scene.load", {"path": SCENE})
        rpg.wait_until(lambda: True if scene_name() == "BattleRuins1" else None, 20.0, "BattleRuins1 active")
        rpg.wait_until(lambda: row(1).strip() or None, 20.0, "HUD ready")

        deadline = time.time() + 220.0
        while time.time() < deadline and not outcome():
            if active() in PLAYER_UNITS:
                play_player_turn()
            else:
                time.sleep(0.25)
        result = outcome()
        print(f"outcome: {result!r}")
    finally:
        rpg.stop()

    text = log.read_text(encoding="utf-8", errors="ignore") if log and log.exists() else ""
    level_lines = [line for line in text.splitlines() if "reached level" in line]
    print(f"level-up lines: {len(level_lines)}")
    for line in level_lines[:6]:
        print("  ", line.strip())

    if result == "Victory!":
        if not level_lines:
            raise SystemExit("victory but no level-up logged")
        print("progression OK (party leveled on victory)")
    else:
        if level_lines:
            raise SystemExit("level-up logged without a victory")
        raise SystemExit(f"progression did not demonstrate a victory reward: {result!r}")


if __name__ == "__main__":
    main()
