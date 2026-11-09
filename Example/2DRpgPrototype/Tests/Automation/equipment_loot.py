"""G2: battle loot -- a won battle drops one item into the bag.

    uv run --frozen --python 3.12 python Example/2DRpgPrototype/Tests/Automation/equipment_loot.py

Drives the real fight to a victory with the same Camp -> ruins -> battle driver
the keyboard main-flow run uses (kbd_main_flow), then reads the battle log for
the drop line Battle.lua writes on a victory ("Battle: loot <id> x1"). It
checks the id is one of the loot table's equippable entries, so the drop feeds
the equipment screen rather than a dead-end item.

The model contract (roll pins a row, award adds to the bag) is covered by
equipment.py's EquipmentSelfTest; this pins the wiring: a real victory actually
rolls and deposits.
"""

from __future__ import annotations

import time
from pathlib import Path

import rpg_control as rpg
import kbd_main_flow as kbd

LOOT_TABLE = {"iron_sword", "leather_armor", "speed_ring"}


def start_with_port() -> tuple[int, Path]:
    session = rpg.start_instance(600)
    return session.port, session.log_path


BAG_ROWS = 6


def ui_visible(entry: str) -> bool:
    try:
        return bool(rpg.call("game.ui.query", {"entry": entry}).get("visible"))
    except SystemExit:
        return False


def bag_items() -> dict[str, int]:
    """Bag contents as name -> count, read while the Inventory is open."""
    counts: dict[str, int] = {}
    for index in range(1, BAG_ROWS + 1):
        label = rpg.call("game.ui.query", {"entry": "Inventory",
                                      "widget": f"BagRow{index}Label"}).get("text") or ""
        label = label.lstrip("> ").strip()
        if not label:
            continue
        name, separator, tail = label.rpartition(" x")
        if separator and tail.isdigit():
            counts[name] = counts.get(name, 0) + int(tail)
        else:
            counts[label] = counts.get(label, 0) + 1
    return counts


def bag_snapshot() -> dict[str, int]:
    rpg.tap("I")
    rpg.wait_until(lambda: True if ui_visible("Inventory") else None, 3.0, "bag open")
    try:
        return bag_items()
    finally:
        rpg.tap("I")
        rpg.wait_until(lambda: True if not ui_visible("Inventory") else None, 3.0,
                       "bag closed")


def item_name(item_id: str) -> str:
    return " ".join(part.capitalize() for part in item_id.split("_"))


def main() -> None:
    port, log = start_with_port()
    kbd.PORT = port
    rpg.CONTROL_PORT = port
    rpg.enter_game()
    try:
        rpg.wait_until(lambda: kbd.scene_name() == "Camp", 20.0, "Camp active")
        # The bag before the fight is the baseline the award is measured against.
        before = bag_snapshot()
        # Walk down onto the RuinsGate door (two cells below the player).
        for _ in range(2):
            kbd.tap("S")
            time.sleep(0.45)
        rpg.wait_until(lambda: kbd.scene_name() == "BattleRuins1", 20.0, "battle scene loaded")
        rpg.wait_until(lambda: kbd.row(1).strip() or None, 20.0, "battle HUD ready")

        deadline = time.time() + 420.0
        while time.time() < deadline and kbd.live_enemies():
            if kbd.active() in kbd.PLAYER_UNITS:
                kbd.play_victory_turn()
            else:
                time.sleep(0.25)
        if kbd.live_enemies():
            raise SystemExit(f"battle not won; still alive: {kbd.live_enemies()}")
        print("battle won")
        # The award has to survive the trip home, so it is read from the bag the
        # player actually sees after the return beat, not from the drop log alone.
        rpg.wait_until(lambda: kbd.scene_name() == "Camp", 25.0, "back in Camp")
        after = bag_snapshot()
    finally:
        rpg.stop()

    text = log.read_text(encoding="utf-8", errors="ignore") if log and log.exists() else ""
    drops = []
    for line in text.splitlines():
        if "Battle: loot " in line:
            drops.append(line.split("Battle: loot ", 1)[1].strip())
    print(f"loot lines: {drops}")
    if not drops:
        raise SystemExit("victory but no loot dropped")
    first = drops[0].split()[0]
    if first not in LOOT_TABLE:
        raise SystemExit(f"dropped '{first}' is not an equippable loot-table id")
    if "x1" not in drops[0]:
        raise SystemExit(f"drop is not a single item: {drops[0]!r}")
    gained = {name: count - before.get(name, 0) for name, count in after.items()
              if count > before.get(name, 0)}
    if not gained:
        raise SystemExit(f"the bag did not gain the drop; before={before} after={after}")
    if len(gained) != 1 or list(gained.values())[0] != 1:
        raise SystemExit(f"the bag gained more than the one drop: {gained}")
    awarded = next(iter(gained))
    if awarded != item_name(first):
        raise SystemExit(f"the bag gained {awarded!r}, but the drop was {first!r}")

    print(f"battle loot OK (dropped {first}, still in the bag back in Camp: {awarded})")


if __name__ == "__main__":
    main()
