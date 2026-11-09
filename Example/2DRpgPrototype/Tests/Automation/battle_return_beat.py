"""Batch 3: the beat after a battle is REAL time, not game time.

    uv run --frozen --python 3.12 python Example/2DRpgPrototype/Tests/Automation/battle_return_beat.py

A finished battle hands the party back after `returnDelay` (2.5 s authored).
That beat is presentation, so it must not depend on the world it is leaving:
this script wins a battle, opens the bag the moment the outcome is up (the bag
is a modal, pausing entry -- the world stops), and asserts the scene still
switches to Camp on the wall clock, that the panel did not survive the transfer,
and that the world is running again afterwards.

Before the beat moved onto the scene transfer, Battle.lua counted it down in
`onUpdate` on the GAME clock: pausing the world here froze the return, and the
player stayed on a finished board until they closed the panel.

The battle is fought by the existing keyboard driver in kbd_main_flow.py (W/A/
S/D + Space, the user's main flow); this script reuses it rather than keeping a
second copy of the turn loop.
"""

from __future__ import annotations

import time

import kbd_main_flow as flow
import rpg_control as rpg

RETURN_DELAY = 2.5


def invoke(name: str, args: dict | None = None) -> object:
    """One call on the persistent control socket.

    The CLI bridge costs a process spawn per call, which is longer than the
    2.5s beat this test samples; the raw socket answers in milliseconds.
    """
    result = rpg.control("invoke", {"name": name, "args": args or {}})
    if isinstance(result, dict) and set(result) == {"result"}:
        result = result["result"]
    return result


def scene_name() -> str:
    try:
        summary = invoke("scene.get_active")
    except (Exception, SystemExit):
        return ""
    return summary.get("name") if isinstance(summary, dict) else ""


def inventory_visible() -> bool:
    try:
        return bool(invoke("game.ui.query", {"entry": "Inventory"}).get("visible"))
    except (Exception, SystemExit):
        return False


def inventory_equip_rejected() -> bool:
    try:
        result = invoke("game.ui.query", {"entry": "Inventory", "widget": "EquipButton"})
    except (Exception, SystemExit):
        return False
    return bool(result.get("visible"))


def player_position() -> tuple[float, float]:
    return rpg.player_position(rpg.player_id())


def main() -> None:
    flow.PORT = flow.boot_into_game()
    rpg.CONTROL_PORT = flow.PORT
    try:
        rpg.wait_until(lambda: scene_name() == "Camp", 20.0, "Camp active")

        # Into the ruins: the gate is two cells south of the Camp spawn.
        for _ in range(2):
            flow.tap("S")
            time.sleep(0.45)
        rpg.wait_until(lambda: scene_name() == "BattleRuins1", 20.0, "battle scene loaded")
        rpg.wait_until(lambda: flow.row(1).strip() or None, 20.0, "battle HUD ready")

        # Fight it out with the keyboard driver, exactly as the main flow does.
        deadline = time.time() + 420.0
        # Stop the moment the outcome appears, not when the roster reads clear:
        # the return beat is only a couple of seconds of wall time, and a turn
        # that kills the last enemy can already be most of the way through it.
        while time.time() < deadline and not flow.observe_outcome():
            who = flow.active()
            if who in flow.PLAYER_UNITS:
                flow.play_victory_turn()
            else:
                time.sleep(0.2)
        if not flow.observe_outcome():
            raise SystemExit(f"battle not won; still alive: {flow.live_enemies()}")

        # The outcome is up and the return is armed. The battle session remains
        # active during this real-time beat, so the modal bag must still be
        # reachable and must remain read-only while the world is paused.
        flow.tap("I")
        rpg.wait_until(lambda: True if inventory_visible() else None, 3.0, "Inventory open over the outcome")
        if scene_name() != "BattleRuins1":
            raise SystemExit("the beat elapsed before the panel opened; rerun to exercise the paused case")
        print("outcome up, bag open, world paused")

        # The transfer is owned by the frame-end flush, which also runs on a
        # paused frame, so Camp arrives on the wall clock. The bag is never
        # closed here; it goes away with the battle scene it belongs to.
        started  = time.time()
        deadline = started + RETURN_DELAY + 6.0
        paused_samples = 0
        while True:
            name = scene_name()
            if name == "Camp":
                break
            if time.time() >= deadline:
                raise SystemExit(f"still in '{name}' {RETURN_DELAY + 6.0}s after opening the bag: "
                                 "the return did not run with the world paused")
            if name == "":
                # The swap itself: the active-scene query answers nothing for the
                # frame or two the old scene is torn down and the new one mounts.
                time.sleep(0.05)
                continue
            if name != "BattleRuins1":
                raise SystemExit(f"unexpected scene '{name}' during the return beat")
            if inventory_visible():
                paused_samples += 1
            time.sleep(0.05)
        elapsed = time.time() - started
        if paused_samples == 0:
            raise SystemExit("no sample showed the bag up over the battle; the paused case was not exercised")
        if elapsed > RETURN_DELAY + 2.0:
            raise SystemExit(f"returned {elapsed:.2f}s after opening the bag; the {RETURN_DELAY}s beat was stretched")
        print(f"returned to Camp after {elapsed:.2f}s, bag up in {paused_samples} paused samples")

        # The panel belonged to the battle scene: it does not follow the party,
        # and its pause hold is released with it.
        rpg.wait_until(lambda: True if not inventory_visible() else None, 3.0, "bag unmounted with the battle")

        # Away from the gate (down), which is the only walkable neighbour: the
        # return marker sits on the south fence row, and the cell above it is the
        # door back into the ruins.
        before = player_position()
        expected = (before[0], before[1] - 1.0)
        moved = rpg.step(rpg.player_id(), "Down", expected)
        if not rpg.near(moved, expected):
            raise SystemExit(f"world still frozen after the return: {before} -> {moved}")

        print("VERIFY: the return beat is real time; a paused panel cannot stall it")
    finally:
        rpg.stop()


if __name__ == "__main__":
    main()
