#!/usr/bin/env python3
"""Report layering leaks: import-layer types, automation vocabulary and pin-style APIs
that reached layers that should not know about them.

Usage:
    uv run --python 3.12 python -m ya_tools.checks.ya_agent_layering_lint            # report only (exit 0)
    uv run --python 3.12 python -m ya_tools.checks.ya_agent_layering_lint --strict   # exit 1 when anything is found

Rules (see .agents/skills/code-review/SKILL.md):
  A  Engine/Source/Framework/{ECS,Scene,Render} must not name Imported* resource types.
  B  ECS/Systems and Render/Render3D must not carry automation-typed plumbing
     (AppAutomation*, *AutomationOverrides*, automationShadowOverrides).
  C  No automation-only API vocabulary (pinToTime, isPinned, _bPinned).

Why "report only" is the default: rules B and C still have known violations while the
import-normalization and fixed-frame reworks land. Once the tree is clean, callers can
switch to --strict and wire it into ./ya ci --group gates.
"""

from __future__ import annotations

import re
import sys
from pathlib import Path

from ya_tools.paths import REPO_ROOT  # the one path authority

ROOT = REPO_ROOT

RULES = {
    "A": (
        "import-layer types in runtime layers",
        [
            "Engine/Source/Framework/ECS",
            "Engine/Source/Framework/Scene",
            "Engine/Source/Framework/Render",
        ],
        re.compile(
            r"\bImported(?:SkeletonAnimationClip|AnimationData|SkeletonData|ModelData|MeshData|MaterialData)\b"
        ),
    ),
    "B": (
        "automation plumbing in framework code",
        [
            "Engine/Source/Framework/ECS/Systems",
            "Engine/Source/Framework/Render/Render3D",
        ],
        re.compile(r"\bAppAutomation\w*|\b\w*AutomationOverrides\w*|\bautomationShadowOverrides\b"),
    ),
    "C": (
        "automation-only API vocabulary",
        ["Engine/Source"],
        re.compile(r"\bpinToTime\b|\bisPinned\b|\b_bPinned\b|\b_pinnedTime\b"),
    ),
}

SOURCE_SUFFIXES = {".h", ".hpp", ".cpp", ".cc", ".inl"}


def iter_files(root: Path):
    for path in sorted(root.rglob("*")):
        if path.is_file() and path.suffix in SOURCE_SUFFIXES:
            yield path


def scan(rule_id: str, description: str, dirs: list[str], pattern: re.Pattern):
    hits = []
    for rel in dirs:
        base = ROOT / rel
        if not base.exists():
            continue
        for path in iter_files(base):
            try:
                text = path.read_text(encoding="utf-8", errors="replace")
            except OSError:
                continue
            for lineno, line in enumerate(text.splitlines(), start=1):
                if pattern.search(line):
                    hits.append((rule_id, description, path.relative_to(ROOT), lineno, line.strip()))
    return hits


def main() -> int:
    strict = "--strict" in sys.argv[1:]
    all_hits = []
    for rule_id, (description, dirs, pattern) in RULES.items():
        hits = scan(rule_id, description, dirs, pattern)
        all_hits.extend(hits)
        print(f"[{rule_id}] {description}: {len(hits)}")
        for _, _, rel, lineno, line in hits:
            print(f"  {rel}:{lineno}: {line}")

    print()
    print(f"total: {len(all_hits)}")
    if strict and all_hits:
        print("layering lint failed (--strict)")
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
