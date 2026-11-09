"""The record: talk, hits, and rewards survive the moment they happened.

An RPG's log is not decoration -- without it the player cannot reconstruct why
the party is hurt or where the coin came from. This drives the three producers
that matter: a dialogue page, a damage line, and the victory reward, all read
back through the panel the player opens with L.
"""

from __future__ import annotations

import time

import rpg_control as rpg
import kbd_main_flow as flow


def log_visible() -> bool:
    try:
        return bool(rpg.call("game.ui.query", {"entry": "LogPanel"}).get("visible"))
    except SystemExit:
        return False


def log_text() -> str:
    try:
        return rpg.call("game.ui.query", {"entry": "LogPanel", "widget": "Body"}).get("text") or ""
    except SystemExit:
        return ""


def close_dialogue(limit: int = 12) -> None:
    """Page through whatever is talking until the panel is gone.

    A modal dialogue owns the keyboard, so pressing L while it is up is read by
    the dialogue, not by the host -- the record would silently never open.
    """
    for _ in range(limit):
        if not flow.dialogue_visible():
            return
        flow.tap("Space")
        time.sleep(0.4)


def open_log() -> str:
    flow.tap("L")
    rpg.wait_until(lambda: True if log_visible() else None, 5.0, "record panel")
    text = log_text()
    flow.tap("L")
    rpg.wait_until(lambda: True if not log_visible() else None, 5.0, "record panel closed")
    return text


def main() -> None:
    flow.PORT = flow.boot_into_game()
    try:
        rpg.wait_until(lambda: flow.scene_name() == "Camp", 20.0, "Camp active")

        # 1) Talk: the elder's greeting is a page the player read.
        flow.tap("W")
        time.sleep(0.5)
        flow.tap("A")
        time.sleep(0.4)
        flow.tap("Space")
        rpg.wait_until(lambda: True if flow.dialogue_visible() else None, 8.0, "elder talking")
        seen = []
        for _ in range(3):
            if not flow.dialogue_visible():
                break
            seen.append(flow.dialogue_text())
            flow.tap("Space")
            time.sleep(0.45)
        close_dialogue()
        print(f"talk pages: {len([s for s in seen if s.strip()])}")

        text = open_log()
        print(f"record after talk: {text.splitlines()[-1] if text.strip() else '<empty>'!r}")
        if "awake" not in text:
            raise SystemExit(f"the greeting was not recorded: {text!r}")

        # 2) Fight: a hit is a fight line, and the panel works inside a battle.
        for _ in range(3):
            flow.tap("S")
            time.sleep(0.45)
        rpg.wait_until(lambda: flow.scene_name() == "BattleRuins1" or None, 25.0, "battle")
        rpg.wait_until(lambda: flow.active() or None, 25.0, "board ready")
        for _ in range(14):
            if flow.active() in flow.PLAYER_UNITS:
                break
            time.sleep(0.4)
        flow.play_victory_turn()

        text = open_log()
        if "hits" not in text:
            raise SystemExit(f"no damage line was recorded: {text[-200:]!r}")
        print("damage line recorded")

        # 3) Win: the reward and the drop land in the same record.
        deadline = time.time() + 300.0
        while time.time() < deadline and not flow.battle_finished():
            if flow.dialogue_visible():
                flow.tap("Space")
                time.sleep(0.4)
                continue
            who = flow.active()
            if who in flow.PLAYER_UNITS:
                flow.play_victory_turn()
            else:
                time.sleep(0.25)
        rpg.wait_until(lambda: flow.scene_name() == "Camp" or None, 25.0, "back in Camp")
        time.sleep(1.2)

        text = open_log()
        for needle, what in (("Victory:", "reward"), ("Obtained", "drop"), ("Fight", "fight lines")):
            if needle not in text:
                raise SystemExit(f"the {what} was not recorded: {text[-240:]!r}")
        print("reward and drop recorded")
        print("record OK (talk, hits, rewards, all readable with L)")
    finally:
        rpg.stop()


if __name__ == "__main__":
    main()
