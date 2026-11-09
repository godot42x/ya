"""Batch 4: equipment is read-only during a battle, and the panel says so.

    uv run --frozen --python 3.12 python Example/2DRpgPrototype/Tests/Automation/battle_equipment_lock.py

Batch 1 made a battle session lock the equipment model (`Party.equip` /
`Party.unequip` answer `battle_read_only`). This script proves the rule where a
player meets it: the real Inventory panel, opened *during* a fight.

The bag has to hold something wearable first, and the only thing that puts
equipment there is winning a battle (the victory drop), so the script wins one
fight, walks back onto the ruins gate, and opens the bag on the second board:

  * the panel opens during the battle (it is modal and pauses the world);
  * clicking Equip and Unequip changes nothing -- the slot stays empty and the
    notice reads "Cannot change equipment during battle";
  * closing the panel resumes the fight.

The keyboard battle driver and the fight itself are the existing main-flow ones
(kbd_main_flow.py); this script adds the equipment-locked assertions on top.
"""

from __future__ import annotations

import time

import kbd_main_flow as flow
import rpg_control as rpg

# Party.equip / Party.unequip answer this code during a battle; the panel owns
# how it reads (Inventory.lua NOTICE_TEXT).
BATTLE_REFUSAL = "Cannot change equipment during battle"
LOOT_SLOTS = ("Iron Sword", "Leather Armor", "Speed Ring")


def scene_name() -> str:
    try:
        summary = rpg.call("scene.get_active")
    except SystemExit:
        return ""
    return summary.get("name") if isinstance(summary, dict) else ""


def widget(name: str) -> dict:
    try:
        result = rpg.call("game.ui.query", {"entry": "Inventory", "widget": name})
    except SystemExit:
        return {}
    return result if isinstance(result, dict) else {}


def text_of(name: str) -> str:
    return (widget(name).get("text") or "").strip()


def inventory_open() -> bool:
    try:
        return bool(rpg.call("game.ui.query", {"entry": "Inventory"}).get("visible"))
    except SystemExit:
        return False


def click(name: str) -> None:
    rpg.call("game.ui.click", {"entry": "Inventory", "widget": name})
    time.sleep(0.4)


def win_battle() -> None:
    """Fight the board out with the keyboard driver; returns once it is won."""
    rpg.wait_until(lambda: flow.row(1).strip() or None, 20.0, "battle HUD ready")
    deadline = time.time() + 420.0
    while time.time() < deadline and flow.live_enemies():
        who = flow.active()
        if who in flow.PLAYER_UNITS:
            flow.play_victory_turn()
        else:
            time.sleep(0.2)
    if flow.live_enemies():
        raise SystemExit(f"battle not won; still alive: {flow.live_enemies()}")


BATTLE_SCENES = ("BattleRuins1", "BattleRuins2")
GATE = (0.5, -7.5)
ELDER_BESIDE = (-0.5, -5.5)


def talk_to_elder() -> None:
    """Walk to the cell under the elder and open his page.

    A battle returns the party away from the camp start, and a tap can leave the
    grid mover mid-step, so approach by observed cell instead of a fixed key
    sequence.
    """
    player = rpg.player_id()
    for _ in range(4):
        x, _y = rpg.player_position(player)
        if abs(x - ELDER_BESIDE[0]) <= 0.4:
            break
        # East of the elder means walking west: D/A name the key, not the goal.
        flow.tap("A" if x > ELDER_BESIDE[0] else "D")
        time.sleep(0.6)
    for _ in range(4):
        x, y = rpg.player_position(player)
        if rpg.near((x, y), ELDER_BESIDE):
            break
        flow.tap("W")
        time.sleep(0.6)
    # Confirm only talks to the cell the player faces, and the elder blocks his
    # own cell: press the direction that turns the player to face him.
    flow.tap("W")
    time.sleep(0.3)
    flow.tap("Space")


def accept_errand(what: str) -> None:
    """Accept the elder's current errand, waiting on the real notice."""
    talk_to_elder()
    body = lambda: rpg.call("game.ui.query", {"entry": "Dialogue", "widget": "Body"}).get("text") or ""
    rpg.wait_until(lambda: body() if "awake" in body().lower() else None, 8.0, "elder greeting")
    for _ in range(8):
        if (rpg.call("game.ui.query", {"entry": "Dialogue", "widget": "Mark1"}).get("text") or "") == ">":
            break
        flow.tap("Space")
        time.sleep(0.4)
    for _ in range(8):
        flow.tap("Space")
        time.sleep(0.5)
        notice = rpg.call("game.ui.query", {"entry": "QuestNotice", "widget": "Title"})
        if notice.get("visible") and notice.get("text") == "Quest accepted":
            break
    else:
        raise SystemExit(f"the elder never handed out {what}")
    for _ in range(8):
        if not rpg.call("game.ui.query", {"entry": "Dialogue", "widget": "Body"}).get("visible"):
            break
        flow.tap("Space")
        time.sleep(0.3)


def enter_ruins(direction: str) -> str:
    """Walk onto the gate and return the board it opened.

    Which board opens is the campaign's call: the deeper hall follows the upper
    one, so either board is a valid landing. The door fires when the gate cell is
    entered, so approach the cell just above it, then step in -- walking blindly
    south leaves the camp through the map edge.
    """
    player = rpg.player_id()
    for _ in range(16):
        if scene_name() in BATTLE_SCENES:
            return scene_name()
        x, y = rpg.player_position(player)
        if rpg.near((x, y), GATE):
            time.sleep(0.8)
            if scene_name() in BATTLE_SCENES:
                return scene_name()
            raise SystemExit(
                f"stood on the gate at {rpg.player_position(player)} and it did not open; "
                f"scene={scene_name()!r}")
        # Line up on the gate's column and the cell directly above it.
        if abs(x - GATE[0]) > 0.4:
            flow.tap("D" if x < GATE[0] else "A")
        elif y > GATE[1] + 0.4:
            flow.tap("S")
        elif y < GATE[1] - 0.4:
            flow.tap("W")
        else:
            flow.tap(direction)
        time.sleep(0.6)
    raise SystemExit(f"did not reach the ruins gate from {rpg.player_position(player)}")


def main() -> None:
    flow.PORT = flow.boot_into_game()
    try:
        rpg.wait_until(lambda: scene_name() == "Camp", 20.0, "Camp active")

        # First fight: the reward is the equipment this test needs in the bag.
        # The gate opens only for an accepted errand, so take it first -- that is
        # the player's route through the chapter.
        accept_errand("the upper hall errand")
        enter_ruins("S")
        win_battle()
        rpg.wait_until(lambda: scene_name() == "Camp", 15.0, "returned to Camp after the victory")
        # The return beat tears the battle down after the scene loads, so let it
        # settle before the next walk: talking or walking into a half-torn battle
        # scene reads as an empty bag with no battle flag.
        rpg.wait_until(lambda: rpg.player_id() or None, 15.0, "player restored at Camp")
        time.sleep(1.5)
        print("won a battle; the drop is in the bag")

        # Second fight: this is the board the equipment lock is checked on. The
        # deeper errand is what opens the next hall, so take it and then walk on.
        accept_errand("the deeper hall errand")
        board = enter_ruins("W")
        rpg.wait_until(lambda: flow.row(1).strip() or None, 20.0, "second battle HUD ready")
        print(f"entered the second battle ({board})")

        # The panel is modal and pauses the world, which is the state the rule
        # has to hold in: a paused world must not unlock the equipment.
        rpg.tap("I")
        rpg.wait_until(lambda: True if inventory_open() else None, 3.0, "Inventory open during the battle")
        if scene_name() != board:
            raise SystemExit("left the battle before the panel could be checked")
        print("bag open during the battle")

        rows = [text_of(f"BagRow{i}Label").lstrip("> ").strip() for i in range(1, 4)]
        if not any(row in LOOT_SLOTS for row in rows):
            raise SystemExit(f"bag holds no equipment to lock: {rows}")
        print(f"bag rows: {rows}")
        if text_of("SlotWeaponLabel") != "-":
            raise SystemExit(f"weapon slot was not empty before the click: {text_of('SlotWeaponLabel')!r}")

        # Select the equipment row itself: the reward coin lands in the bag too,
        # and Equip is only offered for an equippable selection.
        slot = next((i for i in range(1, 4) if rows[i - 1] in LOOT_SLOTS), None)
        if slot is None:
            raise SystemExit(f"no equipment row to select: {rows}")
        click(f"BagRow{slot}")
        if text_of(f"BagRow{slot}Label").lstrip("> ").strip() != rows[slot - 1]:
            raise SystemExit("the selected row does not carry the cursor")

        # Equip is offered and refused: the slot stays empty, the notice says why.
        click("EquipButton")
        notice = text_of("Hint")
        if notice != BATTLE_REFUSAL:
            raise SystemExit(f"equip during battle was not refused: hint={notice!r}")
        if text_of("SlotWeaponLabel") != "-":
            raise SystemExit(f"equip during battle wrote the slot: {text_of('SlotWeaponLabel')!r}")
        print(f"equip refused: {notice!r}")

        # Unequip is refused the same way (nothing to take off, and not allowed).
        click("UnequipButton")
        if text_of("Hint") != BATTLE_REFUSAL:
            raise SystemExit(f"unequip during battle was not refused: hint={text_of('Hint')!r}")
        if text_of("SlotWeaponLabel") != "-":
            raise SystemExit(f"unequip during battle changed the slot: {text_of('SlotWeaponLabel')!r}")
        print("unequip refused the same way")

        # Closing the panel resumes the fight: the board is still there and the
        # world runs again (the HUD keeps its roster, nobody has the outcome up).
        rpg.tap("I")
        rpg.wait_until(lambda: True if not inventory_open() else None, 3.0, "bag closed")
        if scene_name() != board:
            raise SystemExit(f"the battle did not resume; scene is {scene_name()!r}")
        if not flow.row(1).strip():
            raise SystemExit("the turn HUD is empty after closing the bag")
        print("closing the bag resumed the battle")

        print("VERIFY: equipment is read-only during a battle, and the panel says so")
    finally:
        rpg.stop()


if __name__ == "__main__":
    main()
