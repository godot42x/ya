"""The jitter verdict, held to both directions.

A verdict that only ever says "smooth" is worse than no verdict: it makes a
broken tree look fixed. So every case here is paired -- a hop that must be
called a hop, and a travel that must not be.

    uv run --python 3.12 python -m unittest ya_tools.diagnostics.shadow.test_jitter_verdict
"""

from __future__ import annotations

import unittest

from ya_tools.diagnostics.shadow import Analysis, DeltaReport, EdgeTrack, judge_jitter


def _analysis(steps: list[float]) -> Analysis:
    edge = EdgeTrack(rows=(0, 1), columns=(0, 1))
    edge.steps = steps
    edge.positions = [0.0]
    for step in steps:
        edge.positions.append(edge.positions[-1] + step)
    edge.accelerations = [steps[i] - steps[i - 1] for i in range(1, len(steps))]
    return Analysis(
        frames=len(steps) + 1,
        size=(100, 100),
        delta=DeltaReport(moved=True, changed_share=[], peak_share=0.0, peak_frame=0),
        edge=edge,
        dark_share=[],
    )


class HopIsJudgedRed(unittest.TestCase):
    def test_alternating_two_pixel_hop(self):
        """The shape a crawling shadow edge leaves: step, then its own negation."""
        verdict = judge_jitter(_analysis([2.0, -2.0] * 10), still_floor=0.0)
        self.assertEqual(verdict.verdict, "jittery")
        self.assertGreaterEqual(verdict.reversals, 10)

    def test_one_pixel_hop(self):
        """One pixel is the smallest hop the pixel grid can express, and it counts."""
        verdict = judge_jitter(_analysis([1.0, -1.0] * 10), still_floor=0.0)
        self.assertEqual(verdict.verdict, "jittery")

    def test_hop_against_a_measured_floor(self):
        """A hop that clears the still floor by the ratio is red, not amber."""
        verdict = judge_jitter(_analysis([4.0, -4.0] * 10), still_floor=0.5, ratio=5.0)
        self.assertEqual(verdict.verdict, "jittery")
        self.assertEqual(verdict.floor, 0.5)


class TravelIsJudgedGreen(unittest.TestCase):
    def test_steady_pan(self):
        """A monotonic pan is the normal case; calling it a hop makes the tool useless."""
        verdict = judge_jitter(_analysis([-6.0] * 20), still_floor=0.0)
        self.assertEqual(verdict.verdict, "smooth")
        self.assertEqual(verdict.reversals, 0)

    def test_fast_steady_pan(self):
        """Speed is not the defect; changing direction is."""
        verdict = judge_jitter(_analysis([-12.0] * 20), still_floor=0.0)
        self.assertEqual(verdict.verdict, "smooth")

    def test_single_glitch(self):
        """One cascade switch or one dropped frame accelerates once and stops."""
        verdict = judge_jitter(_analysis([-6.0] * 8 + [2.0, -2.0] + [-6.0] * 8), still_floor=0.0)
        self.assertEqual(verdict.verdict, "smooth")
        self.assertLess(verdict.reversals, 3)

    def test_hop_inside_a_noisy_floor(self):
        """On a scene whose still frames already wobble 2 px, a 4 px hop is not evidence."""
        verdict = judge_jitter(_analysis([2.0, -2.0] * 10), still_floor=2.0, ratio=5.0)
        self.assertEqual(verdict.verdict, "smooth")


class RefusalIsItsOwnAnswer(unittest.TestCase):
    def test_without_a_floor(self):
        """The failure that produced a false 'fixed': no floor, so no claim."""
        verdict = judge_jitter(_analysis([2.0, -2.0] * 10))
        self.assertEqual(verdict.verdict, "refused")
        self.assertIn("still", verdict.reason)

    def test_too_few_frames(self):
        verdict = judge_jitter(_analysis([-6.0, -6.0]), still_floor=0.0)
        self.assertEqual(verdict.verdict, "refused")

    def test_refused_is_not_green(self):
        """`ok` is only true for a measured smooth, so a refusal cannot read as green."""
        refused = judge_jitter(_analysis([2.0, -2.0] * 10))
        self.assertFalse(refused.ok)
        self.assertNotEqual(refused.verdict, "smooth")


if __name__ == "__main__":
    unittest.main()
