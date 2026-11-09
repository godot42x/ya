"""Exercise keyboard and mouse settings/dialogue controls across locale changes."""

from __future__ import annotations

import time

import rpg_control as rpg


def query(entry: str, widget: str) -> dict:
    result = rpg.call("game.ui.query", {"entry": entry, "widget": widget})
    if not isinstance(result, dict):
        raise SystemExit(f"game.ui.query {entry}.{widget} returned {result!r}")
    return result


def visible(entry: str) -> bool:
    result = rpg.call("game.ui.query", {"entry": entry})
    return bool(result.get("visible")) if isinstance(result, dict) else False


def main() -> None:
    rpg.start()
    rpg.notify("请勿操作鼠标/键盘", "settings_locale 会移动系统指针，约 10 秒。")
    try:
        entity_id = rpg.reset_town()
        rpg.step(entity_id, "Left", rpg.cell_world(15, 10))
        facing_cell = rpg.cell_world(14, 10)
        rpg.step(entity_id, "Left", facing_cell)
        rpg.tap("Down")
        time.sleep(0.15)
        stayed = rpg.player_position(entity_id)
        if not rpg.near(stayed, facing_cell):
            raise SystemExit(f"facing the NPC moved the player: {stayed}")

        rpg.tap("Space")

        def greeted():
            body = query("Dialogue", "Body")
            text = body.get("text") or ""
            if body.get("visible") and text.endswith("Town!"):
                return text
            return None

        rpg.wait_until(greeted, 2.0, "english greeting")

        rpg.tap("Escape")
        rpg.wait_until(lambda: not visible("Dialogue"),
                       2.0, "dialogue closed")
        time.sleep(0.2)
        rpg.tap("Escape")

        def settings_english():
            title = query("Settings", "Title")
            body = query("Settings", "Body")
            if (
                visible("Settings")
                and title.get("text") == "Settings"
                and "English" in (body.get("text") or "")
            ):
                return body.get("text")
            return None

        rpg.wait_until(settings_english, 2.0, "settings in english")

        def settings_chinese():
            panel = query("Settings", "Body")
            if (visible("Settings") and panel.get("visible")
                    and panel.get("text") == "语言\n中文"
                    and query("Settings", "Title").get("text") == "设置"
                    and query("Settings", "LanguageButtonLabel").get("text") == "中文"
                    and query("Settings", "CloseButtonLabel").get("text") == "关闭"):
                return panel.get("text")
            return None

        rpg.tap("Space")
        switched = rpg.wait_until(settings_chinese, 2.0, "keyboard locale switch")
        if query("Settings", "LanguageButtonLabel").get("text") != "中文":
            raise SystemExit("language button did not update to Chinese")

        rpg.click_widget("Settings", "LanguageButton")
        rpg.wait_until(lambda: "English" in (query("Settings", "Body").get("text") or ""),
                       2.0, "mouse locale switch to English")
        rpg.click_widget("Settings", "LanguageButton")
        switched = rpg.wait_until(settings_chinese, 2.0, "mouse locale switch to Chinese")
        print(switched)
        rpg.capture_evidence("settings-locale", "chinese", {"Settings": ["Title", "Body", "LanguageButton", "CloseButton"]})

        rpg.click_widget("Settings", "CloseButton")
        time.sleep(0.15)

        def settings_closed():
            if not visible("Settings"):
                return True
            return None

        rpg.wait_until(settings_closed, 2.0, "settings closed")
        rpg.tap("Space")
        rpg.wait_until(lambda: visible("Dialogue") and query("Dialogue", "Body").get("visible")
                       and query("Dialogue", "Body").get("text") == "欢迎来到小镇！",
                       2.0, "translated dialogue")
        rpg.capture_evidence("settings-locale", "dialogue-chinese", {"Dialogue": ["Box", "Body"]})
        rpg.tap("Escape")
        rpg.wait_until(lambda: not visible("Dialogue"),
                       2.0, "translated dialogue close")

        rpg.tap("Escape")
        rpg.wait_until(lambda: visible("Settings"),
                       2.0, "settings reopened")
        rpg.tap("Escape")
        rpg.wait_until(settings_closed, 2.0, "keyboard settings close")
    except BaseException as error:
        rpg.capture_evidence("settings-locale", "failure", {"Settings": ["Title", "LanguageButton", "CloseButton"]}, str(error))
        raise
    finally:
        rpg.stop()
        rpg.notify("settings_locale 结束", "可以继续操作鼠标/键盘了。")



if __name__ == "__main__":
    main()
