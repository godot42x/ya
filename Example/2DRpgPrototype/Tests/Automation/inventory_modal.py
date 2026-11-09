"""Batch 2: an operational panel owns input while it is up.

    uv run --frozen --python 3.12 python Example/2DRpgPrototype/Tests/Automation/inventory_modal.py

Loads House -- a scene whose entries carry the declared policy -- and checks the
input contract from time-ui-repair.md §5 end to end:

  * the entry's hotkey opens a hidden panel (nothing ticks a hidden entry, so
    the host runs the command);
  * while it is up the world takes no input and does not advance -- a held key
    moves nobody;
  * the panel's own keys arrive while the world's do not (cursor walks the bag),
    and a key the panel does not want does not reach the world either;
  * one panel owns input at a time: another cannot open underneath;
  * the hotkey closes it, Escape closes it, and input comes back;
  * a dialogue is modal the same way, and Escape with no panel up still opens
    the language card (Player.onCancel), whose own key works while the world is
    frozen.
"""

from __future__ import annotations

import time

import rpg_control as rpg

HOUSE = "Content/Scenes/House.scene.json"
HOUSE_START = (5.5, 4.5)
POT_CELL = (6.5, 4.5)


def query(entry: str, widget: str | None = None) -> dict:
    params = {"entry": entry}
    if widget is not None:
        params["widget"] = widget
    result = rpg.call("game.ui.query", params)
    if not isinstance(result, dict):
        raise SystemExit(f"game.ui.query {entry}/{widget} returned {result!r}")
    return result


def shown(entry: str, widget: str | None = None) -> bool:
    return bool(query(entry, widget).get("visible"))


def text_of(entry: str, widget: str) -> str:
    return query(entry, widget).get("text") or ""


def bag_rows() -> list[str]:
    return [text_of("Inventory", f"BagRow{i}Label").strip() for i in range(1, 7)]


def bag_cursor() -> int:
    """Index (1-based) of the bag row carrying the cursor, 0 when none is."""
    for index, label in enumerate(bag_rows(), start=1):
        if label.startswith(">"):
            return index
    return 0


def player_pos() -> tuple[float, float]:
    return rpg.player_position(rpg.player_id())


def tap_and_settle(key: str, settle: float = 0.25) -> None:
    rpg.tap(key)
    time.sleep(settle)


def expect(condition: bool, what: str) -> None:
    if not condition:
        raise SystemExit(f"FAILED: {what}")
    print(f"  ok: {what}")


def world_is_frozen(key: str) -> None:
    """Hold `key` across several logic frames while something owns input.

    A one-frame press can be dropped at a poll boundary, and a frozen world then
    looks the same as a press that never arrived. The hold spans frames; the
    caller proves the same key moves the player once the panel closes, so the
    pair distinguishes "frozen" from "not listening at all".
    """
    before = player_pos()
    rpg.call("input.inject_key", {"key": key, "action": "hold", "frames": 8})
    time.sleep(0.8)
    after = player_pos()
    expect(rpg.near(after, before), f"held {key} moves nobody ({before} -> {after})")


def main() -> None:
    rpg.start()
    try:
        entity_id = rpg.player_id()
        rpg.call("scene.load", {"path": HOUSE})
        rpg.wait_until(
            lambda: entity_id if rpg.near(player_pos(), HOUSE_START) else None,
            15.0,
            f"player at {HOUSE_START}",
        )
        print(f"player {entity_id} at {player_pos()}")

        # 0. Open the storage pot, so the bag has something to walk over. The
        #    dialogue it raises is a modal entry like the panels are.
        rpg.step(entity_id, "Right", POT_CELL)
        tap_and_settle("Space")
        rpg.wait_until(
            lambda: True if "brass key was inside" in text_of("Dialogue", "Body") else None,
            3.0,
            "pot dialogue",
        )
        expect(shown("Dialogue"), "the pot dialogue is up")
        world_is_frozen("Left")

        # A key the dialogue does not own is swallowed too: it may not close the
        # panel or reach the world.
        tap_and_settle("J")
        expect(shown("Dialogue") and not shown("Journal"), "a panel hotkey cannot open under the dialogue")

        # 1. The dialogue advances and closes on its own key, and the world
        #    comes back: walking resumes.
        tap_and_settle("Space", 0.5)
        rpg.wait_until(lambda: True if not shown("Dialogue") else None, 3.0, "dialogue closed")
        moved = rpg.step(entity_id, "Left", HOUSE_START)
        expect(rpg.near(moved, HOUSE_START), "the world resumes after the dialogue closes")

        # 2. The entry hotkey opens the hidden Inventory.
        expect(not shown("Inventory"), "Inventory starts hidden")
        tap_and_settle("I")
        rpg.wait_until(lambda: True if shown("Inventory") else None, 3.0, "Inventory open")
        expect(shown("Inventory"), "I opens the Inventory (host command)")

        # 3. The world takes no input while the panel is up.
        world_is_frozen("Right")

        # 4. The panel's own keys arrive: the cursor walks the bag rows.
        expect(all(label for label in bag_rows()[:2]), f"bag rows are painted: {bag_rows()[:2]}")
        first = bag_cursor()
        expect(first != 0, f"the bag has a cursor on row {first}")
        tap_and_settle("Down")
        second = bag_cursor()
        expect(second != first, f"Down moves the bag cursor ({first} -> {second})")

        # 5. Confirm stays in the panel: it equips, it does not act on the world
        #    and it does not close the panel.
        tap_and_settle("Space")
        expect(shown("Inventory"), "Space stays in the panel")

        # 6. One panel owns input: another cannot open underneath it.
        tap_and_settle("J")
        expect(not shown("Journal"), "Journal cannot open while Inventory is up")

        # 7. The hotkey closes it and input comes back.
        tap_and_settle("I")
        expect(not shown("Inventory"), "I closes the Inventory again")
        moved = rpg.step(entity_id, "Right", POT_CELL)
        expect(rpg.near(moved, POT_CELL), "input is restored after the panel closes")

        # 8. Escape closes an open panel instead of reaching the world.
        tap_and_settle("J")
        rpg.wait_until(lambda: True if shown("Journal") else None, 3.0, "Journal open")
        world_is_frozen("Right")
        tap_and_settle("Escape")
        expect(not shown("Journal"), "Escape closes the open panel")

        # 9. Escape with no panel up opens the language card (Player.onCancel).
        #    Its own key works while the world is frozen, and Escape closes it.
        tap_and_settle("Escape")
        rpg.wait_until(lambda: True if shown("Settings") else None, 3.0, "Settings open")
        expect(shown("Settings"), "Escape opens the Settings card")
        before_language = text_of("Settings", "Body")
        tap_and_settle("Space")
        after_language = text_of("Settings", "Body")
        expect(after_language != before_language,
               f"Space switches the language inside the card ({before_language!r} -> {after_language!r})")
        world_is_frozen("Left")
        tap_and_settle("Escape")
        expect(not shown("Settings"), "Escape closes the card")

        print("VERIFY: a panel owns input while it is up, and gives it back on close")
    finally:
        rpg.stop()


if __name__ == "__main__":
    main()
