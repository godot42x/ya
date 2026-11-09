"""Save-related drivers never own the normal project's campaign slot."""
from contextlib import ExitStack
import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

import campaign_save_resume
import rpg_control as rpg
from save_fixture import isolated_campaign
import title_screen


class SaveIsolationTest(unittest.TestCase):
    def setUp(self):
        self.stack = ExitStack()
        self.addCleanup(self.stack.close)
        self.root = Path(self.stack.enter_context(tempfile.TemporaryDirectory()))
        self.project = self.root / "Example/Rpg/Rpg.yaproject"
        self.project.parent.mkdir(parents=True)
        self.project.write_text(json.dumps({
            "schemaVersion": 1, "name": "Rpg", "mainModule": "Rpg",
            "modules": ["Rpg.yamodule"], "runtimeWrites": ["Content/Saves/"],
        }), encoding="utf-8")
        (self.project.parent / "Rpg.yamodule").write_text("{}", encoding="utf-8")
        self.original = self.project.parent / "Content/Saves/campaign.save.json"
        self.original.parent.mkdir(parents=True)
        self.sentinel = bytes(range(256))
        self.original.write_bytes(self.sentinel)
        self.stack.enter_context(patch.object(rpg, "ROOT", self.root))
        self.stack.enter_context(patch.object(rpg, "PROJECT", "Example/Rpg/Rpg.yaproject"))
        self.stack.enter_context(patch.object(rpg, "CONTROL_PORT", 1234))
        self.stopped = []
        self.stack.enter_context(patch.object(rpg, "stop", side_effect=lambda: self.stopped.append(rpg.PROJECT)))

    def assert_original(self):
        self.assertEqual(self.original.read_bytes(), self.sentinel)
        self.assertEqual(rpg.PROJECT, "Example/Rpg/Rpg.yaproject")
        self.assertEqual(rpg.CONTROL_PORT, 1234)

    def test_success_uses_empty_slot_and_owned_project(self):
        with isolated_campaign() as save:
            descriptor = Path(rpg.PROJECT)
            self.assertTrue(descriptor.is_file())
            self.assertEqual(save, descriptor.parent / "Content/Saves/campaign.save.json")
            self.assertFalse(save.exists())
            save.write_text("temporary campaign", encoding="utf-8")
            self.assertEqual(self.original.read_bytes(), self.sentinel)
        self.assertFalse(descriptor.parent.exists())
        self.assertEqual(self.stopped, [str(descriptor)])
        self.assert_original()

    def test_failed_and_interrupted_runs_preserve_real_bytes(self):
        for error in (RuntimeError("assertion"), SystemExit(1), KeyboardInterrupt()):
            with self.subTest(error=type(error).__name__):
                with self.assertRaises(type(error)):
                    with isolated_campaign() as save:
                        owned = save.parent.parent.parent
                        save.write_bytes(b"partial save")
                        raise error
                self.assertFalse(owned.exists())
                self.assert_original()

    def test_title_startup_failure_cannot_delete_real_slot(self):
        with patch.object(rpg, "start_title", side_effect=RuntimeError("startup failed")):
            with self.assertRaisesRegex(RuntimeError, "startup failed"):
                title_screen.main()
        self.assert_original()

    def test_campaign_startup_failure_cannot_delete_real_slot(self):
        with patch.object(rpg, "start", side_effect=RuntimeError("startup failed")):
            with self.assertRaisesRegex(RuntimeError, "startup failed"):
                campaign_save_resume.main()
        self.assert_original()

    def test_cleanup_failure_still_restores_driver_state(self):
        with patch.object(rpg, "stop", side_effect=RuntimeError("stop failed")):
            with self.assertRaisesRegex(RuntimeError, "stop failed"):
                with isolated_campaign() as save:
                    owned = save.parent.parent.parent
        self.assertFalse(owned.exists())
        self.assert_original()

    def test_escaping_runtime_write_path_is_rejected(self):
        self.project.write_text(json.dumps({"runtimeWrites": ["../Saves"]}), encoding="utf-8")
        with self.assertRaisesRegex(ValueError, "project-relative"):
            with isolated_campaign():
                self.fail("invalid declaration reached the driver")
        self.assert_original()


if __name__ == "__main__":
    unittest.main()
