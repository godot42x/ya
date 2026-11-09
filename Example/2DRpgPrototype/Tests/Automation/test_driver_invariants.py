"""Invariants behind the RPG drivers that do not need a window."""
import unittest
from unittest.mock import patch

import equipment_loot as loot
import kbd_main_flow as kbd


class RosterTest(unittest.TestCase):
    """A missing order row is unknown, never a kill."""

    def state(self, rows, name):
        with patch.object(kbd, "row", side_effect=lambda i: rows.get(i, "")):
            return kbd.unit_state(name)

    def test_missing_row_is_unknown(self):
        self.assertEqual(self.state({1: "\u25b6 Archer"}, "Bat"), "unknown")

    def test_down_row_reports_down(self):
        self.assertEqual(self.state({1: "Bat  (down)"}, "Bat"), "down")

    def test_alive_row_reports_alive(self):
        self.assertEqual(self.state({1: "Bat 40/40"}, "Bat"), "alive")

    def test_cleared_needs_every_enemy_down(self):
        with patch.object(kbd, "unit_state", side_effect=lambda n: "down"):
            self.assertTrue(kbd.enemies_cleared())
        for missing in kbd.ENEMIES:
            with patch.object(kbd, "unit_state",
                              side_effect=lambda n, m=missing: "unknown" if n == m else "down"):
                self.assertFalse(kbd.enemies_cleared(),
                                 f"{missing} unknown must not count as cleared")

    def test_live_enemies_ignores_unknown(self):
        with patch.object(kbd, "unit_alive", side_effect=lambda n: n == "Slime"):
            self.assertEqual(kbd.live_enemies(), ["Slime"])


# The reply-decoding invariant this suite depends on (a list stays a list; invoke's
# {result: ...} is unwrapped exactly once) moved with the code: it is asserted in
# Script/ya_tools/control/test_rpc.py, where the one client that decodes lives.


class BagParseTest(unittest.TestCase):
    def test_labels_split_counts_and_cursor(self):
        labels = {1: "> Leather Armor", 2: "Coin x5", 3: "", 4: "Iron Sword"}

        def call(method, params):
            index = int(params["widget"].removeprefix("BagRow").removesuffix("Label"))
            return {"text": labels.get(index, "")}

        with patch.object(loot.rpg, "call", side_effect=call):
            self.assertEqual(loot.bag_items(),
                             {"Leather Armor": 1, "Coin": 5, "Iron Sword": 1})

    def test_item_name_matches_drop_ids(self):
        self.assertEqual(loot.item_name("leather_armor"), "Leather Armor")
        self.assertEqual(loot.item_name("speed_ring"), "Speed Ring")


if __name__ == "__main__":
    unittest.main()
