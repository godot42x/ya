"""Boss beats: the warden speaks at the moments that matter, and the board waits.

A tactics fight has no camera to sell a boss, so the drama has to come from
scripted interruptions: it opens with a line, the board freezes while it talks,
and it speaks again the first time its guard breaks. This drives that contract on
the real board -- the intro beat, the pause, and the hp-threshold beat.
"""

from __future__ import annotations

import re
import time

import rpg_control as rpg
import kbd_main_flow as flow

SCENE = "Content/Scenes/BattleRuins3.scene.json"
WARDEN = "Warden"


SEEN: list[str] = []


def record_page(text: str) -> None:
    """Every page the driver advances through, in order, without duplicates."""
    text = (text or "").strip()
    if text and (not SEEN or SEEN[-1] != text):
        SEEN.append(text)


def drain_pages(limit: int = 8) -> int:
    """Advance through whatever is on screen until the panel closes."""
    pages = 0
    for _ in range(limit):
        if not flow.dialogue_visible():
            break
        record_page(flow.dialogue_text())
        flow.tap("Space")
        pages += 1
        time.sleep(0.45)
    return pages


def warden_hp() -> tuple[int, int]:
    for i in range(1, 8):
        text = flow.row(i)
        if WARDEN in text:
            match = re.search(r"(\d+)\s*/\s*(\d+)", text)
            if match:
                return int(match.group(1)), int(match.group(2))
    return -1, -1


def main() -> None:
    flow.PORT = flow.boot_into_game()
    try:
        rpg.call("scene.load", {"path": SCENE})
        rpg.wait_until(lambda: flow.scene_name() if flow.scene_name() == "BattleRuins3" else None,
                       25.0, "BattleRuins3 active")
        rpg.wait_until(lambda: flow.active() or None, 25.0, "board ready")

        flow.ON_DIALOGUE_PAGE = record_page
        seen = SEEN
        # The board has to freeze for its own opening line.
        rpg.wait_until(lambda: True if flow.dialogue_visible() else None, 15.0,
                       "warden intro beat")
        drain_pages()
        intro = " ".join(seen)
        # The beat names its speaker, and the panel paints it: the boss lines are
        # no longer prefixed with "Warden:" by hand.
        who = rpg.call("game.ui.query", {"entry": "Dialogue", "widget": "Speaker"}).get("text")
        if (who or "").strip() != "Warden":
            raise SystemExit(f"the boss beat was not attributed to the Warden: {who!r}")
        print(f"speaker: {who.strip()}")
        print(f"intro pages: {len(seen)}")
        if "light still walks" not in intro:
            raise SystemExit(f"the warden never spoke at the start of the fight: {intro!r}")
        if flow.dialogue_visible():
            raise SystemExit("the intro beat did not close")

        # The fight resumes: an acting unit and an action bar come back.
        rpg.wait_until(lambda: flow.in_action_menu() or flow.active() or None, 10.0,
                       "board resumed after the beat")
        print(f"board resumed on {flow.active()!r}")

        # Second beat: the first time its guard breaks.
        start_hp, max_hp = warden_hp()
        print(f"warden at {start_hp}/{max_hp}")
        threshold = max_hp * 0.66 if max_hp > 0 else 0
        beat_seen = False
        deadline = time.time() + 300.0
        while time.time() < deadline:
            # Beats can open in the middle of a turn and are paged through by the
            # shared driver, so the record is checked after every action rather
            # than only when the panel happens to be up between turns.
            if "stop being gentle" in " ".join(SEEN):
                beat_seen = True
                break
            if flow.dialogue_visible():
                drain_pages()
                continue
            if flow.battle_finished():
                break
            who = flow.active()
            if who in flow.PLAYER_UNITS:
                flow.play_victory_turn()
            else:
                time.sleep(0.25)

        if not beat_seen:
            hp, _ = warden_hp()
            raise SystemExit(f"the guard-break beat never fired (warden {hp}/{max_hp}); "
                             f"pages seen: {SEEN!r}")
        print("guard-break beat seen")

        # Phase three hands the warden a skill that lands one round after it is
        # announced. The announcement is the whole point: the fight becomes a
        # positioning problem instead of a damage race.
        def read_record() -> str:
            """The whole record, not just the visible page.

            The panel shows the newest dozen lines; an announcement made four
            turns ago has scrolled off, so the driver pages up like a player
            would before deciding it never happened."""
            flow.tap("L")
            time.sleep(0.6)
            chunks = []
            try:
                # Each W scrolls the record by one entry, not a screenful: a fight
                # writes dozens of lines, so walk back far enough to reach the beat.
                for _ in range(40):
                    text = rpg.call("game.ui.query", {"entry": "LogPanel", "widget": "Body"}).get("text") or ""
                    chunks.append(text)
                    if "Nothing has happened yet" in text:
                        break
                    flow.tap("W")
                    time.sleep(0.2)
            finally:
                flow.tap("L")
                time.sleep(0.4)
            return chr(10).join(chunks)

        announced = False
        landed = False
        # Sampled while the warning is still up: once the blow lands the line
        # drops it, which is the other half of the contract.
        threat_at_announce = None
        deadline = time.time() + 300.0
        turns = 0
        while time.time() < deadline and not landed:
            if flow.dialogue_visible():
                drain_pages()
                continue
            if flow.battle_finished():
                break
            who = flow.active()
            if who in flow.PLAYER_UNITS:
                flow.play_victory_turn()
                turns += 1
            else:
                time.sleep(0.25)
            # The warning is only on screen for one round, and the record lags
            # several turns behind, so watch the chip every turn instead.
            warn = flow.widget("ThreatValue").get("text") or ""
            if threat_at_announce is None and "the quake" in warn:
                threat_at_announce = warn
            if turns > 0 and turns % 4 == 0:
                text = read_record()
                announced = announced or "begins to gather" in text
                landed = "unleashes" in text
                if not landed and ("Victory" in text or "Defeat" in text):
                    break
            # The order strip shows a fixed number of rows, so a reinforced
            # board can push the warden off it. Ask the record whether the
            # fight is over instead of reading absence as a death.

        text = read_record()
        if not announced:
            raise SystemExit(f"the warden never announced its skill: {text[-200:]!r}")
        if not landed:
            raise SystemExit(f"the announced skill never landed: {text[-200:]!r}")
        print("skill announced one round before it landed")

        # The guard break also starts the collapse: floor that hurts whoever
        # stands on it, and a round budget the fight has to be won inside.
        text = read_record()
        for needle, what in (("calls up 2 Hand", "summoned reinforcements"),
                             ("the cracking floor gives way", "hazard cells"),
                             ("the hall will not hold", "collapse deadline"),
                             ("Warden changes its footing", "behaviour change")):
            if needle not in text:
                raise SystemExit(f"{what} was never announced: {text[-200:]!r}")
        print("the hall announces hazards and a deadline")

        # The same information has to be readable without opening the record:
        # an announced blow the player must scroll back to find is not announced.
        warned = threat_at_announce or ""
        # "next round" while the warning is up, "now" in the round it lands:
        # both are the same line telling the truth at different moments.
        if "the quake" not in warned or ("next round" not in warned and "now" not in warned):
            raise SystemExit(f"the HUD did not show the announced quake: {warned!r}")
        if "the hall" not in warned:
            raise SystemExit(f"the HUD did not show the countdown either: {warned!r}")
        settled = flow.widget("ThreatValue").get("text") or ""
        if "the quake" in settled:
            raise SystemExit(f"the HUD still warns about a blow that landed: {settled!r}")
        if "the hall" not in settled:
            raise SystemExit(f"the countdown vanished with the quake: {settled!r}")
        print(f"the HUD warned {warned!r} and now reads {settled!r}")

        # The wiring, not the rule: the floor must pulse as the rounds turn over.
        # The fight is short enough that playing it out can end before a single
        # round turns, so the driver holds its turns here -- standing still is
        # exactly the situation the hazard exists to punish.
        pulsed = False
        deadline = time.time() + 180.0
        while time.time() < deadline and not pulsed:
            if flow.dialogue_visible():
                drain_pages()
                continue
            if flow.battle_finished():
                break
            who = flow.active()
            if who in flow.PLAYER_UNITS:
                flow.tap("4")          # Wait: hold position, let the round turn
                time.sleep(0.8)
            else:
                time.sleep(0.2)
            pulsed = "the cracking floor shifts" in read_record()
        if not pulsed:
            text = read_record()
            raise SystemExit(f"the floor never pulsed as the rounds turned: {text[-200:]!r}")
        print("the floor pulses with the rounds")
        print("boss beats OK (opens, pauses, quake, collapse, deadline)")
    finally:
        rpg.stop()


if __name__ == "__main__":
    main()
