#!/usr/bin/env python3
"""Every clip-space matrix this repository builds is forwarded by FMath, so the convention is named once.

A projection matrix carries two conventions that have to agree with the rasterizers and the depth state:

    handedness    right-handed  (WorldForward is -Z)
    depth range   0 at the near plane, 1 at the far plane

GLM's defaults are the OpenGL-era pair: right-handed, but -1..1. A direct glm::ortho or glm::perspective
therefore compiles, links and runs, and quietly hands the rest of the engine a matrix it disagrees with.
Two ways that goes wrong, both seen here:

  * an orthographic view whose near half falls outside the clip volume and disappears -- that was the
    editor's Ortho XY screen, entirely black until c9534d54d;
  * a test built on a matrix production never produces. It passes while production is wrong, which is
    worse than a red test because nobody looks at it again.

What is checked is call sites, not the names: prose may mention glm::ortho (this docstring does), a call
may not. FMath lives in Core/Math/Math.h and is the one place that names handedness and depth range; it
forwards to glm::perspectiveRH_ZO, glm::orthoRH_ZO and glm::lookAtRH.

Run: uv run --python 3.12 python -m ya_tools.checks.check_clip_space
Exit 0 when every call site goes through FMath, 1 otherwise.
"""

from __future__ import annotations

import re
import sys
from pathlib import Path

from ya_tools.paths import REPO_ROOT  # the one path authority
from ya_tools import launch  # the one place this tooling records a child process

REPO = REPO_ROOT

# Where the engine's own code lives. Engine/ThirdParty is deliberately absent: GLM's own headers are
# where these functions are defined, and the vendored copy is not ours to edit.
SCAN_ROOTS = ("Engine/Source", "Engine/Test", "Engine/Programs", "Example")
SOURCE_SUFFIXES = (".h", ".hpp", ".cpp", ".cc", ".inl", ".ipp")

# The one file allowed to name GLM's clip-space functions: it is the forwarder.
FORWARDER = "Engine/Source/Framework/Core/0_include/Core/Math/Math.h"

CALL = re.compile(r"\bglm::(perspective|ortho|frustum|lookAt)[A-Za-z0-9_]*\s*\(")

# What to write instead. frustum has no forwarder yet, so the hint says to add one rather than pointing
# at a function that does not exist.
REPLACEMENTS = {
    "perspective": "FMath::perspective(fovYRadians, aspect, near, far)",
    "ortho": "FMath::orthographic(left, right, bottom, top, near, far)",
    "lookAt": "FMath::lookAt(eye, center, up)",
    "frustum": "there is no FMath forwarder for frustum yet -- add one next to FMath::orthographic",
}


def sources() -> list[Path]:
    out = launch.run(["git", "ls-files", *SCAN_ROOTS],
                     cwd=REPO, capture_output=True, text=True, check=True).stdout
    # A path in the index is not a path on disk: a deletion that has not been
    # committed yet still lists here. Reading it would fail the check with a
    # traceback, which reads as "this tree is broken" rather than "this file is gone".
    return [REPO / p for p in out.splitlines()
            if p.endswith(SOURCE_SUFFIXES) and (REPO / p).is_file()]


def find(text: str) -> list[str]:
    """The detector on one blob of source, so the self-test exercises the same expression the tree does."""
    return CALL.findall(text)


def self_test() -> int:
    """A detector that cannot go red is not a checker.

    Known-bad: the two spellings that actually shipped (Camera.h's glm::ortho, TaaTest's projection).
    Known-good: FMath calls, and prose that names GLM without calling it -- the docstrings here mention
    glm::ortho precisely so the rule can be explained, and a text ban would forbid saying what it bans.
    """
    cases = [
        ("bad/ortho", "projectionMatrix = glm::ortho(left, right, bottom, top, near, far);", True),
        ("bad/perspective", "const glm::mat4 m = glm::perspective(1.0f, 1.5f, 0.1f, 100.0f);", True),
        ("bad/lookAt", "input.view = glm::lookAt(eye, center, up);", True),
        ("good/fmath", "projectionMatrix = FMath::orthographic(l, r, b, t, n, f);", False),
        ("good/prose", "// Without GLM_FORCE_DEPTH_ZERO_TO_ONE, glm::ortho maps depth to -1..1.", False),
        ("good/rh_zo_forwarded", "const glm::mat4 p = FMath::perspective(radians, aspect, near, far);", False),
    ]
    failures = 0
    for name, text, expected in cases:
        flagged = bool(find(text))
        verdict = "ok" if flagged == expected else "WRONG"
        if flagged != expected:
            failures += 1
        print(f"  {verdict:5} {name:22} flagged={flagged} expected={expected}")
    if failures:
        print(f"clip-space self-test: {failures} case(s) wrong")
        return 1
    print(f"clip-space self-test: ok ({len(cases)} cases)")
    return 0


def main() -> int:
    findings: list[tuple[str, int, str, str]] = []
    for path in sources():
        relative = path.relative_to(REPO).as_posix()
        if relative == FORWARDER:
            continue
        for number, line in enumerate(path.read_text(errors="replace").splitlines(), start=1):
            for kind in CALL.findall(line):
                findings.append((relative, number, kind, line.strip()))

    for relative, number, kind, text in findings:
        print(f"DIRECT {relative}:{number}  {text}")
        print(f"       use {REPLACEMENTS[kind]}")
    if findings:
        print()
        print(f"{len(findings)} clip-space call(s) bypass FMath: handedness and depth range are decided"
              f" in Core/Math/Math.h, and a matrix built anywhere else silently disagrees with it")
        return 1
    print(f"clip-space: ok ({len(sources())} sources; projections and views go through FMath)")
    return 0


if __name__ == "__main__":
    if "--self-test" in sys.argv[1:]:
        sys.exit(self_test())
    sys.exit(main())
