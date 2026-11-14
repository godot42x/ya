#!/usr/bin/env python3
"""Emit Content/UI/BattleHUD.yaui.json.

The .yaui format is verbose, so it is generated here. The layout is the three
bands UB3 converged on, not the four corner islands UB1 shipped:

  * a top strip: `Round N` and whose turn block it is;
  * one bottom tactical panel: a single action-order row on top (one chip per
    unit), then the acting unit (name, HP bar, damage forecast) beside the action
    buttons and the hint;
  * the `Outcome` banner, centered, shown only when the battle ends.

BattleHUD.lua finds these by name and never bakes the layout into code.
"""
from __future__ import annotations

import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
import ui_format  # noqa: E402  (path set up above)


def text(name: str, value: str, size: int, color: list[float]) -> dict:
    return {"version": 2, "typeId": "engine.text",
            "fields": {"_text": value, "_fontSize": size, "_color": color,
                       "__base__": {"UIElement": {"_name": name}}},
            "children": [], "childSlots": []}


def box_slot(weight: float = 1.0, height: float | None = None,
             width: float | None = None) -> dict:
    """A layout slot. A pinned height/width is what keeps a band from growing:
    an unpinned box reports only the minimum, so a row of entries sized by their
    own text would spill past the panel that is supposed to clip them."""
    slot = {"type": "box", "sizeRule": 0, "weight": weight,
            "margin": {"left": 0.0, "top": 0.0, "right": 0.0, "bottom": 0.0},
            "crossAlignment": 0, "minSize": [0.0, 0.0], "maxSize": [1000000.0, 1000000.0],
            "preferredSize": [0.0, 0.0], "participatesInLayout": True,
            "reserveSpaceWhenHidden": True}
    if height is not None:
        slot["minSize"][1] = height
        slot["maxSize"][1] = height
        slot["preferredSize"][1] = height
    if width is not None:
        slot["minSize"][0] = width
        slot["maxSize"][0] = width
        slot["preferredSize"][0] = width
    return slot


def container(name: str, direction: int, spacing: float, padding: list[float],
              children: list[dict], slot_weight: float = 1.0) -> dict:
    return {"version": 2, "typeId": "engine.container",
            "fields": {"_boxLayout": {"_direction": direction, "_spacing": spacing, "_padding": padding},
                       "__base__": {"UIElement": {"_name": name}}},
            "children": children,
            "childSlots": [box_slot(slot_weight) for _ in children]}


def border(name: str, children: list[dict], slot_weight: float = 1.0,
           color: list[float] | None = None, corner: float = 10.0) -> dict:
    return {"version": 2, "typeId": "engine.border",
            "fields": {"_color": color or [0.08, 0.1, 0.12, 0.9], "_cornerRadius": corner,
                       "__base__": {"UIElement": {"_name": name}}},
            "children": children,
            "childSlots": ([{"type": "content", "hAlign": 0, "vAlign": 0,
                              "padding": {"left": 0.0, "top": 0.0, "right": 0.0, "bottom": 0.0},
                              "preferredSize": [0.0, 0.0]}] if children else []),
            }


def canvas_slot(anchor: list[float], offset: list[float], pivot: list[float],
                max_size: list[float], width_mode: int = 1, height_mode: int = 1,
                fixed: list[float] | None = None) -> dict:
    """A point-anchored canvas slot. anchorY 0 = top, 1 = bottom; `pivot` is which
    point of the panel lands on the anchor."""
    return {
        "type": "canvas",
        "anchorMin": anchor, "anchorMax": anchor,
        "offset": offset, "minSize": [0.0, 0.0], "maxSize": max_size,
        "offsets": {"left": 0.0, "top": 0.0, "right": 0.0, "bottom": 0.0},
        "alignmentH": 0, "alignmentV": 0,
        "widthSizeMode": width_mode, "heightSizeMode": height_mode,
        "pivot": pivot,
        "preferredSize": [0.0, 0.0],
        "fixedSize": fixed or [0.0, 0.0],
    }


def button(name: str, label_name: str) -> dict:
    label = text(label_name, "", 18, [0.94, 0.94, 0.96, 1.0])
    return {"version": 2, "typeId": "engine.button",
            "fields": {"__base__": {"UIElement": {"_name": name}}},
            "children": [label],
            "childSlots": [{"type": "content", "hAlign": 0, "vAlign": 0,
                            "padding": {"left": 6.0, "top": 6.0,
                                        "right": 6.0, "bottom": 6.0},
                            "preferredSize": [0.0, 0.0]}]}


def build() -> dict:
    # Keep these names aligned with BattleHUD.lua. One document, three bands:
    # a top strip, one tactical panel (order row + unit info + actions), and the
    # outcome banner. The unit info and the actions share that panel on purpose:
    # the player reads "who + how hurt + what can I do" in one glance.
    active_row = container("NameRow", 0, 12.0, [0.0, 0.0], [
        text("ActiveName", "Acting: -", 20, [1.0, 1.0, 1.0, 1.0]),
        text("ActiveHp", "", 15, [0.85, 0.95, 0.85, 1.0]),
    ])
    hp_fill = border("ActiveHpFill", [], color=[0.42, 0.85, 0.46, 1.0], corner=2.0)
    hp_track = border("HpTrack", [hp_fill], color=[0.1, 0.12, 0.12, 0.85], corner=3.0)
    hp_track["childSlots"] = [canvas_slot([0.0, 0.0], [0.0, 0.0], [0.0, 0.0],
                                            [132.0, 12.0], fixed=[132.0, 12.0])]
    # Damage forecast: the exact number the pending attack would deal, so it sits
    # under the HP bar it is about to shorten.
    forecast = text("Forecast", "", 16, [1.0, 0.90, 0.50, 1.0])
    party = border("PartyCard", [container("PartyColumn", 1, 8.0, [14.0, 10.0],
                                                [active_row, hp_track, forecast])],
                   color=[0.09, 0.1, 0.12, 0.92], corner=8.0)

    # One horizontal row: move, attack, skill and wait are peers, so they read as
    # a row of choices and the band's height stops depending on how many the unit
    # has. A vertical list grew past the panel once a fourth entry appeared.
    actions = [button(f"ActionButton{i}", f"Action{i}") for i in range(1, 5)]
    action_row = container("ActionRow", 0, 8.0, [0.0, 0.0], actions)
    action_row["childSlots"] = [box_slot(1.0, height=34.0, width=118.0) for _ in actions]
    hint = text("Hint", "", 15, [0.9, 0.94, 1.0, 1.0])
    action_column = container("ActionColumn", 1, 8.0, [16.0, 10.0], [action_row, hint])
    action_column["childSlots"] = [box_slot(1.0, height=34.0), box_slot(1.0, height=18.0)]
    action_bar = border("ActionBar", [action_column],
                        color=[0.07, 0.08, 0.1, 0.94], corner=8.0)

    # Ten rows: four party, up to four enemies, and two summoned things. The row
    # count is a limit of the strip, so it has to cover the widest board the
    # game can produce -- a unit that falls off it cannot be read by anyone.
    order_rows = [text(f"Order{i}", "", 12, [0.82, 0.9, 1.0, 1.0]) for i in range(1, 11)]
    order_strip = container("OrderStrip", 0, 6.0, [4.0, 0.0], order_rows)

    body = container("BodyRow", 0, 12.0, [0.0, 0.0], [party, action_bar])
    # The unit card is narrow; the action column takes the rest of the width.
    body["childSlots"] = [box_slot(0.38), box_slot(1.0)]

    tactical = border("TacticalPanel",
                      [container("TacticalColumn", 1, 8.0, [12.0, 10.0], [order_strip, body])],
                      color=[0.06, 0.07, 0.09, 0.94], corner=10.0)

    round_panel = border("RoundPanel", [container("RoundColumn", 0, 10.0, [14.0, 6.0], [
        text("RoundCaption", "Round", 14, [0.85, 0.82, 0.72, 1.0]),
        text("RoundBadge", "1", 22, [1.0, 0.92, 0.62, 1.0]),
    ])], color=[0.1, 0.1, 0.12, 0.92], corner=8.0)

    # What the enemy has already announced, and how long the fight has left.
    # It belongs on screen rather than in the log: a telegraphed blow the player
    # has to scroll back to read is not a telegraphed blow.
    threat_card = border("ThreatCard", [container("ThreatColumn", 1, 2.0, [12.0, 5.0], [
        text("ThreatCaption", "Incoming", 12, [0.86, 0.72, 0.62, 1.0]),
        text("ThreatValue", "quiet", 16, [1.0, 0.86, 0.62, 1.0]),
    ])], color=[0.12, 0.07, 0.07, 0.92], corner=8.0)

    top_row = container("TopRow", 0, 12.0, [0.0, 0.0], [round_panel, threat_card])
    top_row["childSlots"] = [box_slot(0.0, width=150.0, height=64.0),
                             box_slot(0.0, width=470.0, height=64.0)]

    outcome = text("Outcome", "", 28, [0.95, 0.9, 0.6, 1.0])
    outcome_box = border("OutcomeBox", [container("OutcomeColumn", 1, 0.0, [22.0, 14.0], [outcome])],
                         color=[0.06, 0.07, 0.1, 0.94], corner=10.0)

    return {
        "version": 2, "typeId": "engine.panel",
        "fields": {"__base__": {"UIElement": {"_name": "BattleHUD"}}},
        "behaviors": [{"type": "script.lua", "data": {"script": "ProjectContent://UI/BattleHUD.lua"}}],
        "children": [top_row, tactical, outcome_box],
        "childSlots": [
            # top strip, centred
            canvas_slot([0.5, 0.0], [0.0, 12.0], [0.5, 0.0], [644.0, 64.0]),
            # one tactical panel along the bottom edge
            canvas_slot([0.5, 1.0], [0.0, -16.0], [0.5, 1.0], [940.0, 200.0]),
            # outcome banner, centred
            canvas_slot([0.5, 0.5], [0.0, 0.0], [0.5, 0.5], [520.0, 200.0]),
        ],
    }


def main(argv: list[str]) -> int:
    path = ROOT / "Content/UI/BattleHUD.yaui.json"
    text_block = ui_format.format_document(build())
    if "--check" in argv:
        current = path.read_text(encoding="utf-8")
        if current != text_block:
            print(f"{path} is stale; run {Path(__file__).name}", file=sys.stderr)
            return 1
        print(f"{path} is up to date")
        return 0
    path.write_text(text_block, encoding="utf-8")
    print(f"wrote {path}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
