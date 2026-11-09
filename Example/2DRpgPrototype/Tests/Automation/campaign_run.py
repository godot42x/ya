"""The whole campaign, from the camp to the ending card, in one run.

The player path this pins down:

    Camp: the elder hands out the upper hall
    -> ruins gate -> BattleRuins1 -> win -> back at Camp
    -> the elder hands out the deeper hall -> BattleRuins2 -> win -> Camp
    -> the elder hands out the warden -> BattleRuins3 -> win -> Camp
    -> the ending card, and the title screen behind it

One gate, because it is one route: every step is the previous step's
consequence, and the thing worth proving is that the chain closes. The ruins
gate is the same authored entity throughout -- what changes is the campaign node
behind it, which is the whole point: the route is campaign data, not a door per
chapter with a hard-coded destination.
"""

from __future__ import annotations

import time

import battle_second as second
import kbd_main_flow as flow
import rpg_control as rpg

UPPER = "BattleRuins1"
DEEPER = "BattleRuins2"
CORE = "BattleRuins3"


def scene_name() -> str:
    return flow.scene_name()


def dialogue_body() -> str:
    return rpg.call("game.ui.query", {"entry": "Dialogue", "widget": "Body"}).get("text") or ""


def notice_title() -> str:
    widget = rpg.call("game.ui.query", {"entry": "QuestNotice", "widget": "Title"})
    return (widget.get("text") or "") if widget.get("visible") else ""


# The camp's authored cells: the player starts beside the elder, but a battle
# returns the party to the spawn marker south of the gate. Walking from where
# the player actually is keeps the talk step honest after a fight.
ELDER_BESIDE = (-0.5, -5.5)
START_CELL = (0.5, -5.5)


def walk_to_elder() -> None:
    player = rpg.player_id()
    position = rpg.player_position(player)
    if rpg.near(position, START_CELL):
        rpg.tap("W")
        time.sleep(0.5)
        rpg.tap("A")
        time.sleep(0.4)
    else:
        # A battle returns the party at (-1.5,-6.5). The elder stands on
        # (-0.5,-4.5), so step east into his column and then north into the
        # cell directly below him before facing north.
        rpg.tap("D")
        time.sleep(0.45)
        rpg.tap("W")
        time.sleep(0.45)
        rpg.tap("W")
        time.sleep(0.45)
    rpg.tap("Space")


def accept_errand(expected: str) -> str:
    """Open the elder's errand page and accept it, waiting on the real notice."""
    walk_to_elder()
    rpg.wait_until(lambda: dialogue_body() if "awake" in dialogue_body().lower() else None,
                   6.0, "elder greeting")
    for _ in range(6):
        if (rpg.call("game.ui.query", {"entry": "Dialogue", "widget": "Mark1"}).get("text") or "") == ">":
            break
        rpg.tap("Space")
        time.sleep(0.4)
    accepted = None
    for _ in range(6):
        rpg.tap("Space")
        time.sleep(0.5)
        if notice_title() == "Quest accepted":
            accepted = rpg.call("game.ui.query", {"entry": "QuestNotice", "widget": "Body"}).get("text")
            break
    if accepted is None:
        raise SystemExit(f"the elder never handed out {expected}")
    for _ in range(8):
        if not rpg.call("game.ui.query", {"entry": "Dialogue", "widget": "Body"}).get("visible"):
            break
        rpg.tap("Space")
        time.sleep(0.3)
    return accepted


GATE = (0.5, -7.5)


def walk_into_gate(expected: str) -> None:
    """Walk from wherever the talk left the player onto the ruins gate."""
    player = rpg.player_id()
    for _ in range(6):
        x, y = rpg.player_position(player)
        if rpg.near((x, y), GATE) or scene_name() == expected:
            break
        if x < GATE[0] - 0.4:
            rpg.tap("D")
        elif x > GATE[0] + 0.4:
            rpg.tap("A")
        else:
            rpg.tap("S")
        time.sleep(0.5)
    rpg.wait_until(lambda: scene_name() if scene_name() == expected else None,
                   25.0, f"{expected} through the camp gate")
    # The roster is rebuilt on the board's first logic frame.
    flow.PORT = rpg.CONTROL_PORT
    rpg.wait_until(lambda: flow.active() or None, 25.0, f"{expected} ready for turns")
    # A new board starts clean: the previous fight's banner must not read as this
    # one already being over.
    flow.reset_outcome()


def battle_over() -> bool:
    """The board is done once every enemy is down, the banner is up, or the HUD
    is gone because the return beat already took the party back to camp."""
    return flow.battle_finished()


ROSTERS = {
    "BattleRuins1": ("Bat", "Slime", "Ghost"),
    "BattleRuins2": ("Bat", "Slime", "Ghost", "Wraith"),
    "BattleRuins3": ("Bat", "Slime", "Ghost", "Warden"),
}


def win_and_return(expected_scene: str) -> None:
    """Play player turns until the board is won, then wait for the camp."""
    flow.PORT = rpg.CONTROL_PORT
    flow.expect_enemies(ROSTERS.get(expected_scene, flow.ENEMIES))
    for _ in range(24):
        if battle_over():
            break
        # A turn may end the battle, which unmounts the panel mid-call; that is
        # the win, not a driver failure.
        try:
            flow.play_victory_turn()
        except SystemExit:
            if battle_over():
                break
            raise
    else:
        raise SystemExit(
                f"{expected_scene} was not cleared; rows={[flow.row(i) for i in range(1, 11)]}")
    if not battle_over():
        raise SystemExit(f"{expected_scene} ended without a victory")
    banner = second.outcome_text()
    print(f"  {expected_scene} cleared, banner={banner!r}")
    rpg.wait_until(lambda: scene_name() if scene_name() == "Camp" else None,
                   25.0, "back at Camp")


def main() -> None:
    # Three battles plus two camp interludes: the default 240s ceiling would end
    # the instance in the middle of the last fight.
    rpg.start(lifetime=900)
    # flow.scene_name()/win_battle() read the driver's own port, which rpg.start()
    # has just chosen.
    flow.PORT = rpg.CONTROL_PORT
    try:
        if scene_name() != "Camp":
            raise SystemExit(f"the chapter starts at Camp, got {scene_name()!r}")

        first = accept_errand("the upper hall errand")
        print(f"accepted: {first!r}")
        walk_into_gate(UPPER)
        win_and_return(UPPER)

        # The same gate now leads down: the campaign node moved with the journal.
        second_errand = accept_errand("the deeper hall errand")
        print(f"accepted: {second_errand!r}")
        walk_into_gate(DEEPER)
        win_and_return(DEEPER)

        # Chapter two: the warden. Same gate, third board.
        warden_errand = accept_errand("the warden errand")
        print(f"accepted: {warden_errand!r}")
        walk_into_gate(CORE)
        win_and_return(CORE)

        # The last errand must actually be recorded as done: the ending card only
        # exists because the campaign node behind it closed, so a silent quest
        # failure would otherwise look like a missing UI.
        ending_visible = lambda: bool(rpg.call("game.ui.query", {"entry": "Ending"}).get("visible"))
        if not ending_visible():
            # The card also holds the screen, so this only runs when it did not
            # appear: report the durable record instead of a bare timeout.
            rpg.tap("J")
            rpg.wait_until(
                lambda: rpg.call("game.ui.query", {"entry": "Journal"}).get("visible") or None,
                5.0, "journal after the warden")
            journal = rpg.call("game.ui.query", {"entry": "Journal", "widget": "Body"}).get("text") or ""
            raise SystemExit(
                f"the ending card did not appear; journal says: {journal[:160]!r}")

        # The ending is the reward for the last victory, not a separate scene the
        # player has to find: the camp raises the closing card itself.
        ending = rpg.wait_until(
            lambda: True if rpg.call("game.ui.query", {"entry": "Ending"}).get("visible") else None,
            20.0, "the ending card")
        if not ending:
            raise SystemExit("the campaign ended without showing the ending card")
        title = rpg.call("game.ui.query", {"entry": "Ending", "widget": "Title"}).get("text") or ""
        body = rpg.call("game.ui.query", {"entry": "Ending", "widget": "Body"}).get("text") or ""
        if "quiet" not in title.lower() or len(body) < 40:
            raise SystemExit(f"the ending card is empty: title={title!r} body={body[:40]!r}")
        print(f"ending: {title!r}")

        # Acknowledging it returns to the title, which is where a finished
        # campaign hands control back.
        rpg.tap("Space")
        back_to_title = rpg.wait_until(
            lambda: True if scene_name() == "Title" else None, 20.0, "the title after the ending")
        if not back_to_title:
            raise SystemExit(f"the ending did not return to the title (scene {scene_name()!r})")
        print("campaign OK (both halls -> warden -> ending -> title)")
    finally:
        rpg.stop()


if __name__ == "__main__":
    main()
