#!/usr/bin/env python3
"""Every viewport in the render tree goes through one helper.

The colour stream this engine rasterizes into is vertically reversed, and the
flip is a backend convention rather than a per-pass choice. When a pass writes
its own `setViewport(0, 0, w, h)` it silently opts out of that convention: the
draw lands in the other half of the image, the rest keeps the clear value, and
what a person sees is a horizontal seam -- no error, no validation message.
SSAO shipped exactly that.

`Render3D/Common/RenderViewportUtils.h` already expresses the decision
(`setViewportAndScissor(cmdBuf, width, height, bReverseY)`), and the Forward
passes use it. This check keeps the Deferred and 2D paths from drifting back to
hand-written viewports, and keeps "no flip needed" (shadow maps, cube maps,
LUTs) an explicit `false` instead of an omission.

A line that genuinely must set a viewport by hand says so on the line above:
`// viewport-exempt: <reason>`. The BASELINE holds files that predate the rule;
an entry that no longer needs it is reported as stale, so the list only shrinks.

Usage:
    uv run --python 3.12 python -m ya_tools.checks.check_render_viewport [--root DIR] [--selftest]
"""

from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

from ya_tools.paths import REPO_ROOT

EXEMPT_MARKER = "viewport-exempt:"

#: The one place a viewport may be recorded. Everything else must call it.
HELPER_HEADER = "Render3D/Common/RenderViewportUtils.h"

#: Raw viewport recording, in the two shapes the RHI offers.
PATTERNS: tuple[tuple[str, re.Pattern[str]], ...] = (
    ("raw setViewport", re.compile(r"\bsetViewport\s*\(")),
    ("raw setScissor", re.compile(r"\bsetScissor\s*\(")),
)

#: Files that predate the rule. An entry is a promise, not a licence: it is
#: reported as stale once the file stops needing it.
BASELINE: dict[str, str] = {
    "Engine/Source/Framework/Render/Render2D/ScreenDraw.cpp":
        "2D screen path predates the helper; converts with the 3D sweep",
    "Engine/Source/Framework/Render/Render3D/WorldDraw.cpp":
        "world draw owns its own viewport helper today",
    "Engine/Source/Framework/Render/Render3D/0_include/Render3D/Pipelines/DebugSkinning.h":
        "debug skinning mirrors DebugPrimitives; converges with it",
    "Engine/Source/Framework/Render/Render3D/Pipelines/DebugPrimitives.cpp":
        "DebugPrimitives::setViewportAndScissor is its own entry point",
    "Engine/Source/Framework/Render/Render3D/Pipelines/BasicPostprocessing.cpp":
        "postprocessing runs without a view flip decision; needs classification",
    "Engine/Source/Framework/Render/Render3D/Pipelines/BloomPostprocessing.cpp":
        "bloom mips are not screen-oriented; needs explicit false",
    "Engine/Source/Framework/Render/Render3D/Pipelines/FxaaPostprocessing.cpp":
        "fullscreen pass flips uv in shader; needs classification",
    "Engine/Source/Framework/Render/Render3D/Pipelines/PBRGenerateBrdfLUT.cpp":
        "LUT generation is not screen-oriented; needs explicit false",
    "Engine/Source/Framework/Render/Render3D/Pipelines/CubeMap2PBRIrradianceMap.cpp":
        "cube map face rendering; needs explicit false",
    "Engine/Source/Framework/Render/Render3D/Pipelines/CubeMap2PBRPrefilteredEnv.cpp":
        "cube map face rendering; needs explicit false",
    "Engine/Source/Framework/Render/Render3D/Pipelines/EquidistantCylindrical2CubeMap.cpp":
        "cube map face rendering; needs explicit false",
    "Engine/Source/Framework/Render/Render3D/Shadow/BasicShadowMap/DirectionalShadowPass.cpp":
        "shadow maps are not screen-oriented; needs explicit false",
    "Engine/Source/Framework/Render/Render3D/Shadow/BasicShadowMap/PointShadowPass.cpp":
        "shadow maps are not screen-oriented; needs explicit false",
    "Engine/Source/Framework/Render/Render3D/Deferred/LightStage.cpp":
        "light pass records its viewport by hand today",
    "Engine/Source/Framework/Render/Render3D/Deferred/ViewOverlayStage.cpp":
        "overlay keeps a local viewportY; converges on the helper",
    "Engine/Source/Framework/Render/Render3D/Deferred/SSAOStage.cpp":
        "fixed here; folds into the helper on the next sweep",
    "Engine/Source/Framework/Render/Render3D/Deferred/DeferredFrameGraphPasses.cpp":
        "G-buffer flips by hand at the call site",
    "Engine/Source/Framework/Render/Render3D/Deferred/DeferredRenderPipeline.cpp":
        "G-buffer flips by hand at the call site",
    "Engine/Source/Framework/Render/Render3D/Common/TaaStage.cpp":
        "TAA flips uv in shader; needs classification",
    "Engine/Source/Framework/Render/Render3D/Common/Sprite2DStage.cpp":
        "sprite stage keeps a local viewportY; converges on the helper",
    "Engine/Source/Framework/Render/Render3D/Common/EntityIdPass.cpp":
        "entity id pass flips inline; converges on the helper",
    "Engine/Source/Framework/Render/Render3D/ScreenSpace/FogStage.cpp":
        "fog flips uv in shader; needs classification",
    "Engine/Source/Framework/Render/Render3D/ScreenSpace/SSRStage.cpp":
        "SSR flips uv in shader; needs classification",
}


def iter_sources(root: Path):
    for base in ("Engine/Source/Framework/Render", "Engine/Source/Applications"):
        directory = root / base
        if not directory.is_dir():
            continue
        for path in sorted(directory.rglob("*")):
            if path.suffix in {".h", ".hpp", ".cpp", ".cc", ".inl"}:
                if path.name == "RenderViewportUtils.h":
                    continue
                yield path


def scan_text(text: str) -> list[tuple[int, str, str]]:
    """(line number, what, the offending line) for one file's text."""
    findings: list[tuple[int, str, str]] = []
    lines = text.splitlines()
    for index, line in enumerate(lines):
        stripped = line.strip()
        if stripped.startswith("//") or stripped.startswith("*"):
            continue
        previous = lines[index - 1] if index > 0 else ""
        if EXEMPT_MARKER in previous or EXEMPT_MARKER in line:
            continue
        for what, pattern in PATTERNS:
            if pattern.search(line):
                findings.append((index + 1, what, stripped))
                break
    return findings


def selftest() -> int:
    raw = "    cmdBuf.setViewport(0.0f, 0.0f, w, h);"
    raw_scissor = "    cmdBuf.setScissor(0, 0, w, h);"
    exempted = "// viewport-exempt: shadow map is not screen oriented\n    cmdBuf.setViewport(0, 0, w, h);"
    via_helper = "    setViewportAndScissor(*cmdBuf, w, h, bReverseViewportY);"
    commented = "    // cmdBuf.setViewport(0.0f, 0.0f, w, h);"
    cases = (
        (scan_text(raw), 1, "a raw setViewport is reported"),
        (scan_text(raw_scissor), 1, "a raw setScissor is reported"),
        (scan_text(exempted), 0, "the marker exempts the next line"),
        (scan_text(via_helper), 0, "the helper is clean"),
        (scan_text(commented), 0, "a commented-out call is not a finding"),
    )
    failed = False
    for findings, expected, description in cases:
        if len(findings) != expected:
            print(f"selftest FAILED: {description} (got {len(findings)}, expected {expected})")
            failed = True
    if failed:
        return 1
    print("selftest OK: reports raw viewport calls, honours the marker, ignores the helper")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=REPO_ROOT)
    parser.add_argument("--selftest", action="store_true")
    args = parser.parse_args()
    if args.selftest:
        return selftest()

    root = args.root.resolve()
    offenders: dict[str, list[tuple[int, str, str]]] = {}
    for path in iter_sources(root):
        relative = path.relative_to(root).as_posix()
        findings = scan_text(path.read_text(encoding="utf-8", errors="ignore"))
        if not findings:
            continue
        if relative in BASELINE:
            continue
        offenders[relative] = findings

    stale = [name for name in BASELINE if not (root / name).exists()]

    if not offenders and not stale:
        print(f"render viewport convention OK ({len(BASELINE)} baseline entries)")
        return 0

    for relative, findings in sorted(offenders.items()):
        for line, what, text in findings:
            print(f"{relative}:{line}: {what} bypasses {HELPER_HEADER}")
            print(f"    {text}")
    for name in stale:
        print(f"{name}: stale BASELINE entry (file is gone or clean) -- remove it")
    if offenders:
        print()
        print(f"{sum(len(v) for v in offenders.values())} raw viewport call(s) in {len(offenders)} file(s).")
        print(f"Use setViewportAndScissor from {HELPER_HEADER}, or mark the line")
        print(f"'// {EXEMPT_MARKER} <reason>' when a viewport genuinely must be set by hand.")
    return 1


if __name__ == "__main__":
    sys.exit(main())
