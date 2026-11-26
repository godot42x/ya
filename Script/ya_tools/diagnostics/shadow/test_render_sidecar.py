"""Bidirectional self-check for the consumed-cascade sidecar gate.

A recording that ran 4 cascades must pass --expected-cascades 4 and refuse
--expected-cascades 2. The refuse is exit 2, not a flicker-red.

    uv run --python 3.12 python -m unittest ya_tools.diagnostics.shadow.test_render_sidecar
"""

from __future__ import annotations

import json
import tempfile
import unittest
from pathlib import Path

from ya_tools.diagnostics.shadow import (
    ConfigRefused,
    load_render_sidecar,
    main as shadow_main,
    require_expected_cascades,
)
from ya_tools import capture


FOUR_LAYER = {
    "schema": "ya.record.render.v1",
    "pipeline": "Deferred",
    "cascades": 4,
    "resolution": 4096,
    "splits": [0.02, 0.1, 0.5],
    "biasTexels": 2.0,
    "filter": "hard",
    "framesInFlight": 2,
    "waitGpuPerFrame": True,
}


def _write_sidecar(directory: Path, payload: dict) -> None:
    (directory / "render.json").write_text(json.dumps(payload))


def _write_dummy_frames(directory: Path, count: int, payload: bytes = b"frame") -> None:
    directory.mkdir(parents=True, exist_ok=True)
    for index in range(count):
        (directory / f"frame_{index:05d}.png").write_bytes(payload)


class RequireExpectedCascadesTest(unittest.TestCase):
    def test_expected_4_recorded_4_passes(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            directory = Path(tmp)
            _write_sidecar(directory, FOUR_LAYER)
            sidecar = require_expected_cascades(directory, 4)
            self.assertEqual(sidecar["cascades"], 4)

    def test_expected_2_recorded_4_refuses(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            directory = Path(tmp)
            _write_sidecar(directory, FOUR_LAYER)
            with self.assertRaises(ConfigRefused) as raised:
                require_expected_cascades(directory, 2)
            self.assertEqual(raised.exception.exit_code, 2)
            self.assertIn("recorded cascades=4 expected=2", str(raised.exception))
            self.assertIn("not a flicker verdict", str(raised.exception))

    def test_missing_sidecar_refuses_when_expected(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            with self.assertRaises(ConfigRefused) as raised:
                require_expected_cascades(Path(tmp), 4)
            self.assertEqual(raised.exception.exit_code, 2)
            self.assertIn("missing render.json", str(raised.exception))

    def test_no_expected_does_not_refuse_missing(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            self.assertIsNone(require_expected_cascades(Path(tmp), None))

    def test_load_sidecar_roundtrip(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            directory = Path(tmp)
            _write_sidecar(directory, FOUR_LAYER)
            loaded = load_render_sidecar(directory)
            self.assertEqual(loaded["cascades"], 4)
            self.assertEqual(loaded["framesInFlight"], 2)


class CaptureCheckGateTest(unittest.TestCase):
    def _run(self, out: Path, expected: int | None) -> int:
        def fake_run(engine_args: list[str]):
            directory = Path(engine_args[engine_args.index("--record-dir") + 1])
            count = int(engine_args[engine_args.index("--record-count") + 1])
            _write_dummy_frames(directory, count)
            _write_sidecar(directory, FOUR_LAYER)
            return type("R", (), {"returncode": 0})()

        argv = [
            "check",
            "--scene", str(out / "scene.json"),
            "--out", str(out),
            "--count", "2",
        ]
        out.mkdir(parents=True, exist_ok=True)
        (out / "scene.json").write_text("{}")
        if expected is not None:
            argv += ["--expected-cascades", str(expected)]
        return capture.main(argv, run=fake_run, project=None)

    def test_check_expected_4_recorded_4_passes(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            self.assertEqual(self._run(Path(tmp) / "out", 4), 0)

    def test_check_expected_2_recorded_4_refuses(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            self.assertEqual(self._run(Path(tmp) / "out", 2), 2)


class ShadowAnalyseGateTest(unittest.TestCase):
    def test_analyse_expected_2_recorded_4_refuses_before_frames(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            directory = Path(tmp)
            _write_sidecar(directory, FOUR_LAYER)
            code = shadow_main(["analyse", "--frames", str(directory), "--expected-cascades", "2"])
            self.assertEqual(code, 2)


if __name__ == "__main__":
    unittest.main()
