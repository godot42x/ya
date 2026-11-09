"""Fast regressions for player-path observation and pointer injection."""
import json
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

import rpg_control as rpg


class PointerDriverTest(unittest.TestCase):
    def observation(self, **rect):
        return {"visible": True, "window_rect": {"x": 10, "y": 20, "w": 40, "h": 30, **rect},
                "window_extent": {"w": 640, "h": 480}}

    def test_window_points_are_not_rescaled_as_presentation_pixels(self):
        self.assertEqual(rpg.pointer_center(self.observation()), (30, 35))

    def test_hidden_empty_nonfinite_and_offscreen_widgets_fail(self):
        hidden = self.observation()
        hidden["visible"] = False
        for observation in (hidden, {}, self.observation(w=0), self.observation(x=-10),
                            self.observation(y=470), self.observation(w=float("nan"))):
            with self.subTest(observation=observation), self.assertRaises(ValueError):
                rpg.pointer_center(observation)

    def test_click_dispatches_pointer_events_not_semantic_activation(self):
        calls = []
        def call(method, params):
            calls.append((method, params))
            return self.observation() if method == "game.ui.query" else {}
        with patch.object(rpg, "call", side_effect=call), patch.object(rpg.time, "sleep"):
            rpg.click_widget("Settings", "LanguageButton")
        self.assertEqual([name for name, _ in calls], ["game.ui.query"] + ["input.inject_mouse"] * 3)
        self.assertEqual([params.get("action") for _, params in calls[1:]], [None, "down", "up"])
        self.assertTrue(all(params["x"] == 30 and params["y"] == 35 for _, params in calls[1:]))

    def test_no_pointer_or_keyboard_fallback_for_invisible_widget(self):
        with patch.object(rpg, "call", return_value={"visible": False}) as call:
            with self.assertRaises(ValueError):
                rpg.click_widget("Dialogue", "ContinueButton")
        self.assertEqual(call.call_count, 1)


class PointerNoticeTest(unittest.TestCase):
    def test_suite_run_stays_quiet(self):
        with patch.dict(rpg.os.environ, {"YA_RPG_SUITE": "1"}), \
                patch.object(rpg.subprocess, "run") as run:
            rpg.notify("请勿操作鼠标/键盘", "battle_mouse")
        run.assert_not_called()

    def test_direct_run_uses_the_shared_helper(self):
        with patch.object(rpg.subprocess, "run") as run:
            with patch.dict(rpg.os.environ, {}, clear=False):
                rpg.os.environ.pop("YA_RPG_SUITE", None)
                rpg.notify("结束", "可以继续", "sub")
        argv = run.call_args.args[0]
        # The helper is a Python script now: assert the concrete script, and that it
        # runs on *this* interpreter. "ends with python3" was a guess about the
        # interpreter's file name (uv's is python3.12), not a property we need.
        self.assertEqual(argv[1], str(rpg.NOTICE))
        self.assertEqual(argv[0], sys.executable)
        self.assertEqual(argv[2:], ["结束", "可以继续", "sub"])


class EvidenceTest(unittest.TestCase):
    def test_blank_screenshot_cannot_pass(self):
        from PIL import Image
        def capture(method, params):
            Image.new("RGB", (64, 64), "black").save(params["path"])
            return {}
        with tempfile.TemporaryDirectory() as directory, patch.object(rpg, "ROOT", Path(directory)), patch.object(rpg, "control", side_effect=capture):
            with self.assertRaisesRegex(RuntimeError, "blank"):
                rpg.capture_evidence("case", "blank", {})
            evidence = json.loads((Path(directory) / "Engine/Saved/Automation/player-paths/case/blank.json").read_text())
            self.assertIn("capture_error", evidence)

    def test_nonblank_screenshot_records_metrics(self):
        from PIL import Image
        def capture(method, params):
            image = Image.new("RGB", (64, 64), "black")
            image.paste("white", (0, 0, 32, 64))
            image.save(params["path"])
            return {}
        with tempfile.TemporaryDirectory() as directory, patch.object(rpg, "ROOT", Path(directory)), patch.object(rpg, "control", side_effect=capture):
            rpg.capture_evidence("case", "visible", {})
            evidence = json.loads((Path(directory) / "Engine/Saved/Automation/player-paths/case/visible.json").read_text())
            self.assertGreater(evidence["image"]["stddev"], 2)
            self.assertNotIn("capture_error", evidence)

    def test_capture_failure_preserves_original_test_failure(self):
        with tempfile.TemporaryDirectory() as directory, patch.object(rpg, "ROOT", Path(directory)), patch.object(rpg, "control", side_effect=RuntimeError("connection closed")):
            rpg.capture_evidence("case", "failure", {}, "button did not respond")
            evidence = json.loads((Path(directory) / "Engine/Saved/Automation/player-paths/case/failure.json").read_text())
            self.assertEqual(evidence["error"], "button did not respond")
            self.assertEqual(evidence["capture_error"], "connection closed")


if __name__ == "__main__":
    unittest.main()
