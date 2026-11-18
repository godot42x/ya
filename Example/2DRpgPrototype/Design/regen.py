#!/usr/bin/env python3
"""Regenerate the project's design mocks, or --check them against the disk.

Same discipline as the repo-level Design/regen.py: a generated file that nobody can
reproduce is not a source. --check re-runs generation into a temp tree and compares
byte for byte, so a hand edit to mock/*.svg fails instead of drifting.
"""

from __future__ import annotations

import filecmp
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
GENERATOR = HERE / "gen_dialogue_mock.py"
MOCK = HERE / "mock"


def run_into(directory: Path) -> None:
    code = (
        "import importlib.util, pathlib, sys\n"
        f"spec = importlib.util.spec_from_file_location('gen', r'{GENERATOR}')\n"
        "module = importlib.util.module_from_spec(spec)\n"
        "spec.loader.exec_module(module)\n"
        f"module.HERE = pathlib.Path(r'{directory}')\n"
        "module.main()\n"
    )
    subprocess.run([sys.executable, "-c", code], check=True, cwd=HERE,
                   stdout=subprocess.DEVNULL)


def main() -> int:
    if "--check" in sys.argv:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "mock").mkdir()
            shutil.copy(HERE / "tokens.json", root / "tokens.json")
            run_into(root)
            names = sorted(p.name for p in (root / "mock").glob("*.svg"))
            stale = [n for n in names if not (MOCK / n).exists()
                     or not filecmp.cmp(root / "mock" / n, MOCK / n, shallow=False)]
            extra = sorted(p.name for p in MOCK.glob("*.svg") if p.name not in names)
            if stale or extra:
                print("design mocks are stale:", ", ".join(stale + extra))
                print("run: uv run --python 3.12 python Example/2DRpgPrototype/Design/regen.py")
                return 1
            print(f"design mocks are current ({len(names)} states)")
            return 0

    run_into(HERE)
    print(f"regenerated {len(list(MOCK.glob('*.svg')))} states in {MOCK}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
