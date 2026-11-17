import contextlib
import io
import unittest
from unittest import mock

from ya_tools.checks import ya_lint_candidates as candidates

HEAD = "\x01aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\x00[editor] fix per-node attach\n"
DIFF = (
    "diff --git a/x b/y\n"
    "--- a/x\n"
    "+++ b/Engine/Source/Applications/GameEditor/UI/Sections/EditorMeshRendererSection.cpp\n"
    "@@ -0,0 +1,2 @@\n"
    "+    ui::attach(tree, *row, child);\n"
    "+    const_cast<int*>(ptr);\n"
)
LOG = HEAD + DIFF


class SuggestTest(unittest.TestCase):
    def test_reports_both_directions(self):
        with mock.patch.object(candidates, "git", return_value=LOG):
            out = io.StringIO()
            with contextlib.redirect_stdout(out):
                self.assertEqual(candidates.main(["main..HEAD"]), 0)
        text = out.getvalue()
        self.assertIn("corrections (1)", text)
        self.assertIn("enforced by rule ui-attach", text)
        self.assertIn("const-cast", text)
        self.assertIn("NOT ENFORCED", text)

    def test_covered_signal_is_not_proposed_again(self):
        log = (
            "\x01bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb\x00[core] leave a note\n"
            "diff --git a/x b/y\n"
            "--- a/x\n"
            "+++ b/Engine/Source/Framework/Core/Example.cpp\n"
            "@@ -0,0 +1 @@\n"
            "+// TODO: fix later\n"
        )
        with mock.patch.object(candidates, "git", return_value=log):
            out = io.StringIO()
            with contextlib.redirect_stdout(out):
                self.assertEqual(candidates.main(["main..HEAD"]), 0)
        text = out.getvalue()
        self.assertIn("todo-owner", text)
        self.assertIn("already covered", text)
