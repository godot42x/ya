"""Content-format guards: `.yaui.json` documents stay compact and in sync."""
import json
import subprocess
import sys
import unittest
from pathlib import Path

from ya_tools.paths import REPO_ROOT as ROOT
sys.path.insert(0, str(ROOT / "Example/2DRpgPrototype/Tools"))
import ui_format  # noqa: E402

HUD_GENERATOR = ROOT / "Example/2DRpgPrototype/Tools/make_battle_hud.py"


class CompactDocumentTest(unittest.TestCase):
    def documents(self):
        return ui_format.discover()

    def test_documents_exist(self):
        self.assertTrue(self.documents(), "no .yaui.json documents found")

    def test_every_document_is_compact(self):
        stale = [str(path.relative_to(ROOT)) for path in self.documents()
                 if ui_format.format_text(path.read_text(encoding="utf-8"))
                 != path.read_text(encoding="utf-8")]
        self.assertEqual(stale, [], "run Example/2DRpgPrototype/Tools/ui_format.py")

    def test_formatting_preserves_the_document(self):
        for path in self.documents():
            text = path.read_text(encoding="utf-8")
            self.assertEqual(json.loads(ui_format.format_text(text)), json.loads(text),
                             f"{path.name} changed meaning when reformatted")

    def test_formatting_is_idempotent(self):
        for path in self.documents():
            once = ui_format.format_text(path.read_text(encoding="utf-8"))
            self.assertEqual(ui_format.format_text(once), once, path.name)


class HudGeneratorTest(unittest.TestCase):
    def test_generator_matches_the_shipped_asset(self):
        result = subprocess.run([sys.executable, str(HUD_GENERATOR), "--check"],
                                capture_output=True, text=True)
        self.assertEqual(result.returncode, 0,
                         (result.stdout + result.stderr).strip())


if __name__ == "__main__":
    unittest.main()
