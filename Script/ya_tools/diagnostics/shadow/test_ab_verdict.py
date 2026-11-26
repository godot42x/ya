"""Bidirectional self-check for the A/B verdict.

The verdict decides whether a patch shows on screen, so a wrong answer is
expensive in both directions: a false green hides a regression, and a false red
sends someone to "fix" a recording that never moved. Each case below is one of
those two failures.

    uv run --python 3.12 python -m unittest ya_tools.diagnostics.shadow.test_ab_verdict
"""

from __future__ import annotations

import tempfile
import unittest
from pathlib import Path

import numpy as np
from PIL import Image

from ya_tools.diagnostics.shadow import (
    SignalRefused,
    ab_main,
    compare_recordings,
    motion_floor,
    verdict,
)


def _write_frames(directory: Path, frames: list[np.ndarray]) -> None:
    directory.mkdir(parents=True, exist_ok=True)
    for index, array in enumerate(frames):
        Image.fromarray(array.astype(np.uint8), mode="RGB").save(
            directory / f"frame_{index:05d}.png")


def _moving_frames(count: int, shift: int = 40) -> list[np.ndarray]:
    """A patch of light that walks one step per frame, so the recording moves."""
    frames = []
    for index in range(count):
        canvas = np.zeros((32, 64, 3), dtype=np.int16)
        start = index * shift % 48
        canvas[8:16, start:start + 12] = 200
        frames.append(canvas)
    return frames


def _still_frames(count: int) -> list[np.ndarray]:
    canvas = np.zeros((32, 64, 3), dtype=np.int16)
    canvas[8:16, 10:22] = 200
    return [canvas.copy() for _ in range(count)]


class AbVerdictTest(unittest.TestCase):
    def test_a_difference_is_believed_without_any_motion(self) -> None:
        # The two recordings differ, so the patch did something -- whether or not
        # the frames moved on their own.
        result = {"frames": 4, "counts": [0, 900, 900], "peak": 900}
        floor = {"steps": [0.0, 0.0, 0.0], "median": 0.0, "peak": 0.0}
        ok, line = verdict("pinned", result, floor, expect_signal=True)
        self.assertTrue(ok, line)
        self.assertIn("SIGNAL", line)

    def test_a_zero_on_a_still_recording_is_refused_not_green(self) -> None:
        # This is the failure that cost this tree two rounds: a zero was read as
        # "the patch changes nothing" when the recording never moved the channel.
        result = {"frames": 4, "counts": [0, 0, 0], "peak": 0}
        floor = {"steps": [0.0, 0.0, 0.0], "median": 0.0, "peak": 0.0}
        ok, line = verdict("still", result, floor, expect_signal=True)
        self.assertFalse(ok, line)
        self.assertIn("REFUSED", line)

    def test_a_zero_on_a_moving_recording_is_a_regression(self) -> None:
        result = {"frames": 4, "counts": [0, 0, 0], "peak": 0}
        floor = {"steps": [2.0, 2.0, 2.0], "median": 2.0, "peak": 2.0}
        ok, line = verdict("caster", result, floor, expect_signal=True)
        self.assertFalse(ok, line)
        self.assertIn("REGRESSED", line)

    def test_an_unexpected_difference_fails(self) -> None:
        result = {"frames": 4, "counts": [0, 7], "peak": 7}
        floor = {"steps": [1.0], "median": 1.0, "peak": 1.0}
        ok, line = verdict("control", result, floor, expect_signal=False)
        self.assertFalse(ok, line)
        self.assertIn("CHANGED", line)

    def test_no_difference_on_moving_frames_is_green_when_expected(self) -> None:
        result = {"frames": 4, "counts": [0, 0], "peak": 0}
        floor = {"steps": [1.5], "median": 1.5, "peak": 1.5}
        ok, line = verdict("control", result, floor, expect_signal=False)
        self.assertTrue(ok, line)


class AbRecordingTest(unittest.TestCase):
    def test_frame_zero_is_excluded_because_it_is_uninitialised(self) -> None:
        # Frame 0 differs on this tree for reasons unrelated to any patch, so
        # counting it would manufacture a difference.
        with tempfile.TemporaryDirectory() as one, tempfile.TemporaryDirectory() as two:
            moving = _moving_frames(4)
            _write_frames(Path(one), moving)
            _write_frames(Path(two), moving)
            # Perturb only frame 0 in the second recording.
            first = moving[0].copy()
            first[0:4, 0:4] = 255
            moving_two = [first] + moving[1:]
            _write_frames(Path(two), moving_two)
            result = compare_recordings(Path(one), Path(two))
        self.assertEqual(result["peak"], 0, "frame 0 must not count")
        self.assertEqual(len(result["counts"]), 3)

    def test_a_differing_frame_is_counted(self) -> None:
        with tempfile.TemporaryDirectory() as one, tempfile.TemporaryDirectory() as two:
            _write_frames(Path(one), _moving_frames(4))
            changed = _moving_frames(4)
            changed[2] = changed[2].copy()
            changed[2][20:28, 0:10] = 250
            _write_frames(Path(two), changed)
            result = compare_recordings(Path(one), Path(two))
        self.assertEqual(result["counts"][1], 80)  # 8 rows * 10 columns

    def test_unequal_runs_are_refused(self) -> None:
        with tempfile.TemporaryDirectory() as one, tempfile.TemporaryDirectory() as two:
            _write_frames(Path(one), _moving_frames(4))
            _write_frames(Path(two), _moving_frames(6))
            with self.assertRaises(SignalRefused):
                compare_recordings(Path(one), Path(two))

    def test_motion_floor_separates_still_from_moving(self) -> None:
        with tempfile.TemporaryDirectory() as still, tempfile.TemporaryDirectory() as moving:
            _write_frames(Path(still), _still_frames(4))
            _write_frames(Path(moving), _moving_frames(4))
            still_floor = motion_floor(Path(still))
            moving_floor = motion_floor(Path(moving))
        self.assertEqual(still_floor["median"], 0.0)
        self.assertGreater(moving_floor["median"], 0.05)

    def test_cli_exits_two_when_a_recording_is_missing(self) -> None:
        with tempfile.TemporaryDirectory() as one:
            _write_frames(Path(one), _moving_frames(4))
            code = ab_main(["--a", str(Path(one) / "missing"), "--b", one])
        self.assertEqual(code, 2)

    def test_cli_reports_signal_as_success(self) -> None:
        with tempfile.TemporaryDirectory() as one, tempfile.TemporaryDirectory() as two:
            _write_frames(Path(one), _moving_frames(4))
            changed = _moving_frames(4)
            changed[1] = changed[1].copy()
            changed[1][0:4, 0:4] = 255
            _write_frames(Path(two), changed)
            code = ab_main(["--a", one, "--b", two, "--expect-signal"])
        self.assertEqual(code, 0)


if __name__ == "__main__":
    unittest.main()
