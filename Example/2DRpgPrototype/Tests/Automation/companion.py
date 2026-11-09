"""G3: recruit and deploy a companion, then observe it in the next battle."""

from __future__ import annotations

import time

import rpg_control as rpg


def scene_name() -> str:
    result = rpg.call("scene.get_active")
    return result.get("name", "") if isinstance(result, dict) else ""


def tap(key: str) -> None:
    rpg.call("input.inject_key", {"key": key, "action": "down"})
    time.sleep(0.08)
    rpg.call("input.inject_key", {"key": key, "action": "up"})
    time.sleep(0.18)


def dialogue_body() -> str:
    result = rpg.call("game.ui.query", {"entry": "Dialogue", "widget": "Body"})
    return result.get("text", "") if isinstance(result, dict) else ""


def dialogue_visible() -> bool:
    return bool(rpg.call("game.ui.query", {"entry": "Dialogue"}).get("visible"))


def open_dialogue(what: str) -> None:
    """Reopen the page and wait until it really carries text.

    The confirm right after a modal closed only rearms the player's interaction
    edge, and a freshly opened page is visible a frame or two before its body
    lands. A fixed double-tap here is a flake: it sometimes presses into the
    empty page, which advances or closes it. So press only while the page is
    down, and never press a page that is up but still blank.
    """
    deadline = time.time() + 4.0
    while time.time() < deadline:
        if dialogue_visible() and dialogue_body().strip():
            return
        if dialogue_visible():
            time.sleep(0.1)     # up but blank: let the text land
            continue
        tap("Space")
        time.sleep(0.12)
    raise SystemExit(f"dialogue never opened for {what}: {dialogue_body().strip()!r}")


def advance_to(expected: str, what: str) -> None:
    """Press through the open page until it shows the expected line.

    A blank body means either "still rendering" or "closed"; only the latter is
    reopened. Pressing on a blank body is what used to skip the page.
    """
    deadline = time.time() + 4.0
    while time.time() < deadline:
        body = dialogue_body().strip()
        if body == expected:
            return
        if not body:
            if not dialogue_visible():
                open_dialogue(what)
            else:
                time.sleep(0.1)
            continue
        tap("Space")
        time.sleep(0.12)
    raise SystemExit(f"never showed {what}: {dialogue_body().strip()!r}")


def choices() -> list[tuple[str, bool]]:
    """Each visible choice and whether it is the one currently marked."""
    rows = []
    for i in range(1, 5):
        label = rpg.call("game.ui.query", {"entry": "Dialogue", "widget": f"Choice{i}"}).get("text") or ""
        mark = rpg.call("game.ui.query", {"entry": "Dialogue", "widget": f"Mark{i}"}).get("text") or ""
        if label.strip():
            rows.append((label.strip(), mark.strip() != ""))
    return rows


def select_choice(contains: str) -> bool:
    """Move the marker onto the choice whose text contains `contains`.

    Pressing Down once assumes the marker starts on the first choice and that
    the list does not wrap. Both are wrong: the move wraps, so a blind press can
    land on the *other* option and the confirm then does the opposite of what the
    test meant. Read the marker, move until it is where it should be."""
    for _ in range(6):
        rows = choices()
        target = next((i for i, (label, _) in enumerate(rows) if contains.lower() in label.lower()), None)
        if target is None:
            raise SystemExit(f"no choice mentions {contains!r}: {rows!r}")
        current = next((i for i, (_, marked) in enumerate(rows) if marked), 0)
        if current == target:
            return True
        tap("Down" if target > current else "Up")
        time.sleep(0.2)
    return False


def main() -> None:
    rpg.start()
    try:
        rpg.enter_game()
        player = rpg.wait_until(lambda: rpg.player_id(), 15.0, "Camp player")

        # Camp starts at world (0.5, -5.5). Mira is at (1.5, -4.5), so face
        # north from the cell below her; the blocked step changes facing but
        # does not enter her cell.
        rpg.step(player, "Right", (1.5, -5.5))
        tap("Up")
        tap("Space")
        rpg.wait_until(lambda: "Mira" in dialogue_body() or None, 3.0, "Mira dialogue")

        # First Space completes the reveal; second confirms the first choice.
        tap("Space")
        tap("Space")
        rpg.wait_until(lambda: "ready for the next battle" in dialogue_body() or None,
                       3.0, "Mira recruited")
        tap("Space")
        rpg.wait_until(lambda: not bool(rpg.call("game.ui.query", {"entry": "Dialogue"}).get("visible")),
                       3.0, "Mira dialogue closed")
        time.sleep(0.35)

        # The deployment choice must survive a close: bench Mira, close the page,
        # talk again, deploy her. Driving it by *state* is the point -- read the
        # page, act only if it disagrees, and repeat until it agrees. A dropped
        # key then costs a retry instead of turning into a wrong assertion two
        # pages later.
        benched = False
        for _ in range(3):
            open_dialogue("Mira deployment status")
            if "staying at camp" in dialogue_body():
                benched = True
                break
            select_choice("camp")
            tap("Space")
            rpg.wait_until(lambda: dialogue_body().strip() == "I will stay at camp for now." or None,
                           3.0, "Mira benched")
            tap("Space")
            rpg.wait_until(lambda: not bool(rpg.call("game.ui.query", {"entry": "Dialogue"}).get("visible")),
                           3.0, "Mira bench dialogue closed")
            time.sleep(0.35)
        if not benched:
            open_dialogue("Mira deployment status")
            raise SystemExit(
                f"the deployment choice never stuck: {dialogue_body().strip()!r}")

        open_dialogue("Mira bench status")
        advance_to("I am staying at camp for the next battle.", "Mira bench status")
        tap("Space")
        rpg.wait_until(lambda: dialogue_body().strip() == "I will join the next battle." or None,
                       3.0, "Mira deployed")
        tap("Space")
        rpg.wait_until(lambda: not bool(rpg.call("game.ui.query", {"entry": "Dialogue"}).get("visible")),
                       3.0, "Mira deploy dialogue closed")

        # Return to the gate at world (0.5, -7.5). The Door/Fade path keeps
        # Persist.party alive across the scene transfer.
        rpg.step(player, "Left", (0.5, -5.5))
        rpg.step(player, "Down", (0.5, -6.5))
        rpg.step(player, "Down", (0.5, -7.5))
        rpg.wait_until(lambda: scene_name() if scene_name() == "BattleRuins1" else None,
                       20.0, "BattleRuins1 after recruitment")

        rows = []
        for i in range(1, 8):
            row = rpg.call("game.ui.query", {"entry": "BattleHUD", "widget": f"Order{i}"})
            text = row.get("text", "") if isinstance(row, dict) else ""
            if text.strip():
                rows.append(text.strip())
        if not any("Mira" in row for row in rows):
            raise SystemExit(f"Mira was not deployed into the battle order: {rows!r}")

        names = {e.get("name") for e in rpg.call("entity.list") if isinstance(e, dict)}
        if "UnitMira" not in names:
            raise SystemExit("UnitMira is missing from the battle scene")
        print("companion joined and entered battle:", rows)
    finally:
        rpg.stop()


if __name__ == "__main__":
    main()
