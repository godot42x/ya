#!/usr/bin/env python3
"""Gate: the indexed-texture artifacts must be exactly what the generator produces.

The two Slang files and the generated C++ table spell the profile capacities. Nothing else may spell them, so the
only way this stays true is that a checkout can regenerate them and compare. That is what this gate does, through
the generator's own --check mode rather than a second copy of the rules:

  * a hand-edited artifact fails (the loader then reads a table no build can reproduce);
  * a profile edit that forgot to regenerate fails;
  * an edit that does not touch what the generator reads -- adding an axis, rewording the policy prose in the
    config's why section -- does NOT fail, because the fingerprint covers only the consumed keys.

Run from anywhere; it resolves the repo root from its own path.
"""
from __future__ import annotations

import sys
from pathlib import Path

from ya_tools.paths import REPO_ROOT  # the one path authority

REPO = REPO_ROOT
SHADER = REPO / "Engine" / "Shader"


def main() -> int:
    sys.path.insert(0, str(SHADER))
    import indexed_texture_gen  # noqa: E402  (the generator is the single source of these rules)

    stale = indexed_texture_gen.generate(check=True)
    if stale:
        print(
            f"indexed texture artifacts: {stale} stale. Run"
            " 'uv run --python 3.12 python Engine/Shader/indexed_texture_gen.py' and commit the result.",
            file=sys.stderr,
        )
        return 1
    print("indexed texture artifacts: up to date")
    return 0


if __name__ == "__main__":
    sys.exit(main())
