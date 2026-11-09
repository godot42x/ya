"""Two layers, one screen: the HUD yields to a panel.

A battle HUD and a modal panel used to fight for the same pixels: the turn order
sat half-transparent under the dialogue card and both were readable, which reads
as two UIs arguing. The host now fades HUD entries whenever a modal screen is up.
This drives that contract -- full strength with the board alone, dimmed behind a
panel, restored when the panel closes.
"""

from __future__ import annotations

import time

import rpg_control as rpg
import kbd_main_flow as flow

SCENE = "Content/Scenes/BattleRuins3.scene.json"
FULL = 0.99
DIMMED = 0.40


def hud_opacity() -> float:
    try:
        value = rpg.call("game.ui.query", {"entry": "BattleHUD"}).get("opacity")
    except SystemExit:
        return -1.0
    return float(value) if isinstance(value, (int, float)) else -1.0


def label_visibility() -> dict[str, bool]:
    """Name plates are world text, not UI entries: they need their own check."""
    out = {}
    for entity in rpg.call("entity.list"):
        if not isinstance(entity, dict):
            continue
        name = str(entity.get("name", ""))
        if not name.startswith("UnitName_"):
            continue
        text = (entity.get("components") or {}).get("Text2DComponent") or {}
        out[name] = bool(text.get("bVisible"))
    return out


def wait_labels(visible: bool, what: str, timeout: float = 6.0) -> dict[str, bool]:
    deadline = time.time() + timeout
    state = {}
    while time.time() < deadline:
        state = label_visibility()
        if state and all(value is visible for value in state.values()):
            return state
        time.sleep(0.12)
    raise SystemExit(f"{what}: name plates are {state}")


def wait_opacity(predicate, what: str, timeout: float = 6.0) -> float:
    deadline = time.time() + timeout
    last = -1.0
    while time.time() < deadline:
        last = hud_opacity()
        if predicate(last):
            return last
        time.sleep(0.12)
    raise SystemExit(f"{what}: the HUD opacity settled at {last}")


def main() -> None:
    flow.PORT = flow.boot_into_game()
    try:
        rpg.call("scene.load", {"path": SCENE})
        rpg.wait_until(lambda: flow.scene_name() if flow.scene_name() == "BattleRuins3" else None,
                       25.0, "BattleRuins3 active")
        rpg.wait_until(lambda: flow.active() or None, 25.0, "board ready")

        # The intro beat is a modal dialogue: the HUD must be out of its way.
        rpg.wait_until(lambda: True if flow.dialogue_visible() else None, 15.0,
                       "the warden's opening beat")
        dimmed = wait_opacity(lambda v: v <= DIMMED, "HUD behind the dialogue")
        print(f"HUD behind the dialogue: {dimmed:.2f}")
        hidden = wait_labels(False, "name plates behind the dialogue")
        print(f"name plates behind the dialogue: {sorted(hidden)}")

        for _ in range(8):
            if not flow.dialogue_visible():
                break
            flow.tap("Space")
            time.sleep(0.45)
        restored = wait_opacity(lambda v: v >= FULL, "HUD restored after the beat")
        print(f"HUD with the board alone: {restored:.2f}")
        wait_labels(True, "name plates back with the board")
        print("name plates restored")

        # The bag is a screen too, and it is not a dialogue.
        flow.tap("I")
        rpg.wait_until(lambda: bool(rpg.call("game.ui.query", {"entry": "Inventory"}).get("visible")) or None,
                       6.0, "bag open")
        dimmed = wait_opacity(lambda v: v <= DIMMED, "HUD behind the bag")
        print(f"HUD behind the bag: {dimmed:.2f}")
        flow.tap("I")
        rpg.wait_until(lambda: not bool(rpg.call("game.ui.query", {"entry": "Inventory"}).get("visible")) or None,
                       6.0, "bag closed")
        restored = wait_opacity(lambda v: v >= FULL, "HUD restored after the bag")
        print(f"HUD after the bag: {restored:.2f}")

        print("hud states OK (one screen at a time)")
    finally:
        rpg.stop()


if __name__ == "__main__":
    main()
