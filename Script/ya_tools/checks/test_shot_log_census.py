"""The shot log census: what counts as a repeating line, and what must not.

A gate that cannot tell "the same message 60 times" from "the same message with a different frame
number 60 times" reports a clean run for exactly the failure it exists to catch, so the normalising
is the thing worth testing.
"""
from __future__ import annotations

import unittest

from ya_tools import shot


class LogCensusTest(unittest.TestCase):
    def test_a_per_frame_line_is_counted_once_it_normalises(self):
        text = "\n".join(f"[Info] tick took {i} ms in frame {i * 3}" for i in range(20))
        offenders = shot.log_census(text, threshold=8)
        self.assertEqual(len(offenders), 1)
        count, line = offenders[0]
        self.assertEqual(count, 20)
        self.assertIn("tick took N ms", line)

    def test_distinct_lines_under_the_threshold_are_not_offenders(self):
        text = "\n".join(f"[Info] step N{i} done" for i in range(20))
        self.assertEqual(shot.log_census(text, threshold=8), [])

    def test_a_line_at_the_threshold_is_allowed(self):
        text = "\n".join("[Warn] same" for _ in range(8))
        self.assertEqual(shot.log_census(text, threshold=8), [])
        self.assertEqual(len(shot.log_census(text, threshold=7)), 1)

    def test_ansi_colour_does_not_split_one_message_into_many(self):
        text = "\n".join(f"\x1b[33m[Warn]\x1b[0m\tCore Foo.cpp:{i} same message" for i in range(12))
        offenders = shot.log_census(text, threshold=8)
        self.assertEqual(len(offenders), 1)
        self.assertEqual(offenders[0][0], 12)
        self.assertNotIn("\x1b", offenders[0][1])

    def test_blank_lines_are_not_counted(self):
        text = "\n\n\n" * 40
        self.assertEqual(shot.log_census(text, threshold=8), [])

    def test_offenders_come_back_worst_first(self):
        text = "\n".join(["[Warn] loud"] * 20 + ["[Warn] quieter"] * 12)
        offenders = shot.log_census(text, threshold=8)
        self.assertEqual([count for count, _ in offenders], [20, 12])


if __name__ == "__main__":
    unittest.main()
