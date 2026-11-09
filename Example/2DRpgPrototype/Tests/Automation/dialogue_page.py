"""R2: face the NPC, confirm, and turn the dialogue to the next page."""

from __future__ import annotations

import time

import rpg_control as rpg


def query(widget: str) -> dict:
    result = rpg.call("game.ui.query", {"entry": "Dialogue", "widget": widget})
    if not isinstance(result, dict):
        raise SystemExit(f"game.ui.query {widget} returned {result!r}")
    return result


def query_body() -> dict:
    return query("Body")


def main() -> None:
    rpg.start()
    rpg.notify("请勿操作鼠标/键盘", "dialogue_page 会移动系统指针，约 12 秒。")
    try:
        entity_id = rpg.reset_town()
        # NPC stands on (14, 9). Two steps left reach (14, 10), the cell above.
        rpg.step(entity_id, "Left", rpg.cell_world(15, 10))
        facing_cell = rpg.cell_world(14, 10)
        arrived = rpg.step(entity_id, "Left", facing_cell)
        # Down is blocked by the NPC, which also turns the player to face them.
        rpg.tap("Down")
        time.sleep(0.15)
        stayed = rpg.player_position(entity_id)
        if not rpg.near(stayed, facing_cell):
            raise SystemExit(f"facing the NPC moved the player: {stayed}")

        rpg.tap("Space")

        def speaker_name() -> str:
            result = rpg.call("game.ui.query", {"entry": "Dialogue", "widget": "Speaker"})
            return (result.get("text") or "").strip() if isinstance(result, dict) else ""

        def page_open():
            body = query_body()
            text = body.get("text") or ""
            if body.get("visible") and text == "Welcome to Tiny Town!":
                return text
            return None

        first = rpg.wait_until(page_open, 2.0, "dialogue page 1")
        # The page names who is talking: this NPC has a voice of its own, and the
        # header must show it instead of the panel's generic label.
        who = speaker_name()
        if who != "Traveler":
            raise SystemExit(f"the dialogue named the speaker {who!r}, expected 'Traveler'")
        print(f"speaker: {who}")
        card = query("Box")
        rpg.pointer_center(card)
        rect = card["window_rect"]
        if rect["y"] + rect["h"] / 2 < card["window_extent"]["h"] / 2:
            raise AssertionError(f"dialogue card is not in the lower screen: {card}")
        # Wait for the visible page to finish, then advance exactly once.
        rpg.click_widget("Dialogue", "ContinueButton")

        def page_turned():
            body = query_body()
            text = body.get("text") or ""
            if body.get("visible") and "fences" in text and text != first:
                return text
            return None

        second = rpg.wait_until(page_turned, 2.0, "dialogue page 2")

        def choices_shown():
            body = query_body()
            text = body.get("text") or ""
            first = query("Choice1")
            third = query("Choice3")
            fourth = query("Choice4")
            fourth_row = query("ChoiceRow4")
            first_text = first.get("text") or ""
            third_text = third.get("text") or ""
            first_rect = first.get("rect") or {}
            third_rect = third.get("rect") or {}
            body_rect = body.get("rect") or {}
            ready = (
                first.get("visible")
                and first_text == "Where is the well?"
                and query("Mark1").get("text") == ">"
                and third.get("visible")
                and third_text == "Goodbye"
                and fourth.get("visible")
                and "danger waiting beyond the fences" in (fourth.get("text") or "")
                and (fourth.get("rect") or {}).get("h", 0) >= 16
                and (fourth_row.get("rect") or {}).get("w", 0) >= (body_rect.get("w") or 0) - 4
                and (first_rect.get("h") or 0) >= 16
                and (third_rect.get("h") or 0) >= 16
                and (third_rect.get("y") or 0) > (first_rect.get("y") or 0)
                and abs((first_rect.get("x") or 0) - (third_rect.get("x") or 0)) <= 16
                and (first_rect.get("w") or 0) >= 800
                and (third_rect.get("w") or 0) >= 800
                and "Where is the well?" not in text
            )
            if "not me." in text and ready:
                return first_text
            return None

        choices = rpg.wait_until(choices_shown, 3.0, "dialogue choices")

        def label_x(name: str) -> float:
            return float((query(name).get("rect") or {}).get("x") or 0)

        for name in ("ChoiceRow1", "ChoiceRow2", "ChoiceRow3", "ChoiceRow4", "CloseButton"):
            rpg.pointer_center(query(name))
        for index in range(1, 5):
            label = query(f"Choice{index}")["window_rect"]
            row = query(f"ChoiceRow{index}")["window_rect"]
            if (label["x"] < row["x"] - 0.5 or label["y"] < row["y"] - 0.5
                    or label["x"] + label["w"] > row["x"] + row["w"] + 0.5
                    or label["y"] + label["h"] > row["y"] + row["h"] + 0.5):
                raise AssertionError(f"choice {index} label overflows its row: {label} vs {row}")
        rpg.capture_evidence("dialogue-page", "choices", {"Dialogue": ["Box", "Body", "Choice1", "Choice4", "ChoiceRow4"]})
        anchored = {name: label_x(name) for name in ("Choice1", "Choice2", "Choice3")}

        def wait_mark(name: str) -> None:
            def ready():
                if query(name).get("text") == ">":
                    return True
                return None

            rpg.wait_until(ready, 1.0, name)

        rpg.tap("Down")
        wait_mark("Mark2")
        rpg.tap("Down")
        wait_mark("Mark3")
        moved = {name: label_x(name) for name in anchored}
        slid = {
            name: moved[name]
            for name, x in anchored.items()
            if abs(moved[name] - x) > 1.0
        }
        if slid:
            raise SystemExit(f"choice labels slid: {anchored} -> {moved}")
        xs = [label_x(name) for name in ("Choice1", "Choice2", "Choice3")]
        if max(xs) - min(xs) > 1.0:
            raise SystemExit(f"choice labels are not one column: {xs}")
        rpg.tap("Up")
        rpg.tap("Up")
        wait_mark("Mark1")
        # Mouse activation follows the same choice transition as keyboard confirm.
        rpg.click_widget("Dialogue", "ChoiceRow1")

        def well_page():
            text = query_body().get("text") or ""
            if "north of the square" in text:
                return text
            return None

        third = rpg.wait_until(well_page, 2.0, "mouse dialogue choice")
        rpg.click_widget("Dialogue", "CloseButton")
        rpg.wait_until(lambda: not query_body().get("visible"), 2.0, "mouse dialogue close")
        print(f"dialogue turned:\n  {first}\n  {second}\n  {choices}\n  {third}")
    except BaseException as error:
        rpg.capture_evidence("dialogue-page", "failure", {"Dialogue": ["Box", "Body", "ContinueButton", "ChoiceRow1", "ChoiceRow4", "CloseButton"]}, str(error))
        raise
    finally:
        rpg.stop()
        rpg.notify("dialogue_page 结束", "可以继续操作鼠标/键盘了。")



if __name__ == "__main__":
    main()
