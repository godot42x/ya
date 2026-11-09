"""C1: the second battle board runs, and its harder roster can be cleared.

BattleRuins2 is the deeper ruin encounter authored from BattleRuins1: same board,
four enemies with raised hp/atk (Slime, Bat, Ghost, Wraith). This drives it with
the shared keyboard driver, so the assertions are the same ones a player path
uses: the roster names them, every enemy goes down, the outcome says Victory, and
the return beat lands back in Camp.
"""
from __future__ import annotations

import time

import kbd_main_flow as flow
import rpg_control as rpg

SCENE = "Content/Scenes/BattleRuins2.scene.json"
ENEMIES = ("Slime", "Bat", "Ghost", "Wraith")


def safe_query(entry: str, widget: str | None = None) -> dict:
    """game.ui.query that tolerates the HUD unmounting when the battle scene ends.

    rpg.call raises SystemExit when the entry is gone, and the return beat can
    tear the HUD down between two probes; a read must not crash the test.
    """
    params = {"entry": entry}
    if widget:
        params["widget"] = widget
    try:
        return rpg.call("game.ui.query", params)
    except SystemExit:
        return {}


def safe_row(index: int) -> str:
    return safe_query("BattleHUD", f"Order{index}").get("text") or ""


def roster() -> str:
    return " | ".join(safe_row(i) for i in range(1, 8))


def enemy_alive(name: str) -> bool:
    for index in range(1, 8):
        text = safe_row(index)
        if name in text:
            return "(down)" not in text
    return False


def outcome_text() -> str:
    widget = safe_query("BattleHUD", "Outcome")
    return (widget.get("text") or "") if widget.get("visible") else ""


def main() -> None:
    log = rpg.start()
    flow.PORT = rpg.CONTROL_PORT
    try:
        rpg.call("scene.load", {"path": SCENE})
        rpg.wait_until(lambda: flow.scene_name() if flow.scene_name() == "BattleRuins2" else None,
                       20.0, "BattleRuins2 active")
        rpg.wait_until(lambda: flow.row(1).strip() or None, 20.0, "battle HUD ready")

        missing = [name for name in ENEMIES if name not in roster()]
        if missing:
            raise SystemExit(f"the deeper roster is missing {missing}; rows={roster()}")
        print(f"roster: {roster()}")

        deadline = time.time() + 420.0
        banner = ""
        while time.time() < deadline:
            alive = [name for name in ENEMIES if enemy_alive(name)]
            if not alive:
                # The banner appears with the outcome and the return beat holds it
                # for a couple of seconds; sample it now instead of after the
                # scene switch, where the HUD no longer exists.
                for _ in range(10):
                    banner = outcome_text()
                    if "Victory" in banner:
                        break
                    time.sleep(0.05)
                break
            if flow.scene_name() != "BattleRuins2":
                raise SystemExit(f"left the battle scene with {alive} still alive")
            if flow.active() in flow.PLAYER_UNITS:
                flow.play_victory_turn()
            else:
                time.sleep(0.2)

        alive = [name for name in ENEMIES if enemy_alive(name)]
        if alive:
            raise SystemExit(f"battle not won; still alive: {alive}; rows={roster()}")
        # The banner is a same-frame read: the return beat can tear the HUD down
        # first. The authoritative record is the instance log checked below, so an
        # empty banner is reported, not failed here.

        rpg.wait_until(lambda: flow.scene_name() if flow.scene_name() == "Camp" else None,
                       25.0, "returned to Camp after the deeper battle")
    finally:
        rpg.stop()

    # The banner can scroll past during the return beat, but the instance log
    # records the outcome itself: only a won battle writes a loot line.
    text = log.read_text(encoding="utf-8", errors="ignore") if log and log.exists() else ""
    if "Battle: loot " not in text and "Victory" not in text:
        raise SystemExit("the battle left no victory record in the instance log")
    for event in ("visited", "victory"):
        expected = f"Battle: {event} scene=BattleRuins2"
        if text.count(expected) != 1:
            raise SystemExit(f"expected exactly one {expected!r} in the battle log")
        if f"Battle: {event} scene=BattleRuins1" in text:
            raise SystemExit("second board incorrectly reported the first board identity")
    print(f"second battle OK (four-enemy roster cleared, banner={banner!r}, correct scene context, back in Camp)")


if __name__ == "__main__":
    main()
