"""Title screen: new game starts the campaign, save point writes it, continue restores it."""

from __future__ import annotations

import time
from pathlib import Path

import rpg_control as rpg
from save_fixture import isolated_campaign

START = (0.5, -5.5)
BESIDE_SAVE_POINT = (-0.5, -5.5)


def scene_name() -> str:
    try:
        result = rpg.call("scene.get_active")
    except Exception:
        return ""
    return result.get("name", "") if isinstance(result, dict) else ""


def widget(name: str) -> str:
    result = rpg.call("game.ui.query", {"entry": "TitleMenu", "widget": name})
    return (result.get("text") or "") if isinstance(result, dict) else ""


def click(widget_name: str) -> None:
    rect = rpg.call("game.ui.query", {"entry": "TitleMenu", "widget": widget_name})["window_rect"]
    cx, cy = rect["x"] + rect["w"] / 2, rect["y"] + rect["h"] / 2
    for action in (None, "down", "up"):
        params = {"x": cx, "y": cy}
        if action:
            params |= {"button": "left", "action": action}
        rpg.call("input.inject_mouse", params)
        time.sleep(0.15)


def _run(save: Path) -> None:
    save.unlink(missing_ok=True)
    try:
        # 1) The game boots into a real title screen, not straight into the hub.
        rpg.start_title()
        try:
            rpg.wait_until(lambda: scene_name() == "Title" or None, 20.0, "Title scene")
            if widget("Title") != "RPG Tactics":
                raise SystemExit(f"title text is wrong: {widget('Title')!r}")
            if "no save" not in widget("ContinueLabel"):
                raise SystemExit(f"Continue should report the missing save: {widget('ContinueLabel')!r}")

            # 2) New Game enters the first playable scene.
            click("NewGameButton")
            rpg.wait_until(lambda: scene_name() == "Intro" or None, 20.0, "intro after New Game")
            pages = 0
            while scene_name() == "Intro" and pages < 6:
                pages += 1
                rpg.tap("Space")
                time.sleep(0.7)
            if pages < 2:
                raise SystemExit(f"the intro showed {pages} page(s); expected the opening text")
            rpg.wait_until(lambda: scene_name() == "Camp" or None, 25.0, "Camp after the intro")

            # 3) The camp save point writes the campaign save.
            player = rpg.player_id()
            if not rpg.near(rpg.player_position(player), START):
                raise SystemExit(f"new game did not start at Camp start: {rpg.player_position(player)}")
            rpg.step(player, "Left", BESIDE_SAVE_POINT)
            rpg.tap("A")
            time.sleep(0.4)
            rpg.tap("Space")
            rpg.wait_until(
                lambda: (lambda body: body if "written down" in body else None)(
                    (rpg.call("game.ui.query", {"entry": "Dialogue", "widget": "Body"}).get("text") or "")),
                6.0, "save point dialogue")
            if not save.exists():
                raise SystemExit("the save point did not write the campaign save")
        finally:
            rpg.stop()

        # 4) A fresh boot offers Continue and restores the saved world.
        rpg.start_title()
        try:
            rpg.wait_until(lambda: scene_name() == "Title" or None, 20.0, "Title scene again")
            rpg.wait_until(lambda: widget("ContinueLabel") == "Continue" or None, 10.0,
                           "Continue enabled by the save")
            click("ContinueButton")
            restored = rpg.wait_until(
                lambda: scene_name() if scene_name() in ("Camp", "BattleRuins1") else None,
                25.0, "scene restored by Continue")
            print(f"continue restored scene: {restored}")
        finally:
            rpg.stop()
    finally:
        save.unlink(missing_ok=True)
    print("title screen OK (new game -> camp -> save point -> continue restores)")


def main() -> None:
    with isolated_campaign() as save:
        _run(save)


if __name__ == "__main__":
    main()
