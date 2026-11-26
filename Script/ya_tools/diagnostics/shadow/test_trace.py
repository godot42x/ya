"""Bidirectional self-check for the render-graph trace reader.

The reader exists because a screenshot cannot be trusted on this tree: the
readback races the GPU and returns black frames often enough that a green or a
red means nothing. The trace is deterministic, so the reader must be too.

Each case is a shape that actually occurred while chasing the shadow bug:

    uv run --python 3.12 python -m unittest ya_tools.diagnostics.shadow.test_trace
"""

from __future__ import annotations

import tempfile
import unittest
from pathlib import Path

from ya_tools.diagnostics.shadow import trace


def _write(text: str) -> Path:
    handle = tempfile.NamedTemporaryFile("w", suffix=".log", delete=False)
    handle.write(text)
    handle.close()
    return Path(handle.name)


def _dump(*passes: str) -> str:
    body = "".join(f"  [{i}:1] {name}\n" for i, name in enumerate(passes))
    return f"order({len(passes)})\n{body}"


class TraceReaderTest(unittest.TestCase):
    def test_cascades_before_light_pass(self) -> None:
        log = _write(_dump(
            "Deferred GBuffer.view1",
            "Directional Shadow Cascade 0.view0",
            "Directional Shadow Cascade 1.view0",
            "Deferred Light.view1",
        ) + "dependencies(4)\nissues(0)\n")
        report = trace.parse(log)
        ok, line = report.verdict()
        self.assertTrue(ok, line)
        self.assertIn("precede", line)
        self.assertEqual(report.cascade_dumps()[0].cascades, [0, 1])

    def test_cascade_after_light_is_red(self) -> None:
        # The bug this whole investigation was about: the light ran between
        # cascade 1 and cascade 2 and sampled the previous frame.
        log = _write(_dump(
            "Deferred GBuffer.view1",
            "Directional Shadow Cascade 0.view0",
            "Deferred Light.view1",
            "Directional Shadow Cascade 1.view0",
        ) + "dependencies(2)\nissues(0)\n")
        ok, line = trace.parse(log).verdict()
        self.assertFalse(ok, line)
        self.assertIn("AFTER", line)

    def test_no_cascade_at_all_is_red_and_names_the_switch(self) -> None:
        # quality Off removes every cascade even with directionalEnabled true;
        # the message has to say so or the next person tunes distance forever.
        log = _write(_dump(
            "Deferred GBuffer.view1",
            "Deferred Light.view1",
        ) + "dependencies(1)\nissues(0)\n")
        ok, line = trace.parse(log).verdict()
        self.assertFalse(ok, line)
        self.assertIn("quality", line)

    def test_a_log_with_no_dump_is_red(self) -> None:
        log = _write("nothing rendered here\n")
        ok, line = trace.parse(log).verdict()
        self.assertFalse(ok, line)
        self.assertIn("never compiled", line)

    def test_graph_issues_are_reported(self) -> None:
        log = _write(_dump("Deferred GBuffer.view1") + "issues(2)\n")
        report = trace.parse(log)
        self.assertEqual(report.issue_counts, [2])

    def test_shadow_imports_are_listed(self) -> None:
        log = _write(
            "ImportBound texture 'DirectionalShadow.Depth.0' scope=1 handle=3\n"
            "ImportBound texture 'ViewColor' scope=1 handle=4\n")
        report = trace.parse(log)
        shadowed = [i for i in report.imports if "Shadow" in i]
        self.assertEqual(shadowed, ["DirectionalShadow.Depth.0"])

    def test_cli_exits_two_without_a_log(self) -> None:
        self.assertEqual(trace.main([]), 2)

    def test_cli_exits_two_for_a_missing_file(self) -> None:
        self.assertEqual(trace.main(["/nope/missing.log"]), 2)


if __name__ == "__main__":
    unittest.main()
