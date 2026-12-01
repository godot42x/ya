#!/usr/bin/env python3
"""Screen space has one convention, and it is stated in one place.

Two rules, both about a decision not getting a second copy:

1. Every C++ viewport goes through a named entry of
   `RHI/Core/RenderingInfoUtils.h`: `setGeometryViewport` (scene geometry, the
   colour-stream direction applies), `setFullscreenViewport` (one fullscreen
   triangle whose uv comes from the clip position) or `setOffscreenViewport`
   (shadow map, cube face, LUT). A raw `setViewport`/`setScissor` pair, or the
   primitive `setViewportAndScissor(.., bool)` called directly, is how a pass
   used to opt out silently: the draw landed in the other half of the image, the
   rest kept the clear value, and a person saw a horizontal seam -- no error, no
   validation message. SSAO shipped exactly that, and the same bool then became a
   per-effect UBO field copied into four shaders.

2. No shader outside `Common/ScreenSpace.slang` may flip a y axis. A fullscreen
   pass derives uv from the clip position and samples with it; a second flip
   anywhere makes the uv and the write address rows one apart, so every sample
   reads its own mirror. The flip the storage layout really needs lives in that
   one header, beside the derivation that needs it.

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

#: The one place a viewport may be recorded, and the named entries that say why.
HELPER_HEADER = "RHI/Core/RenderingInfoUtils.h"
ALLOWED_ENTRIES = ("setSceneViewport", "setGeometryViewport", "setFullscreenViewport", "setOffscreenViewport")

#: Raw viewport recording, in the shapes the RHI offers.
PATTERNS: tuple[tuple[str, re.Pattern[str]], ...] = (
    ("raw setViewport", re.compile(r"\bsetViewport\s*\(")),
    ("raw setScissor", re.compile(r"\bsetScissor\s*\(")),
    ("the primitive viewport builder", re.compile(r"\bviewport_detail\s*::\s*apply\s*\(")),
)

#: Where the shader rule applies, and the single file allowed to flip an axis.
SHADER_ROOT = "Engine/Shader/Slang"
SHADER_SINGLE_SOURCE = "Engine/Shader/Slang/Common/ScreenSpace.slang"
#: A second copy of *the convention* -- a policy flag in a UBO, or the derivation
#: written out again instead of calling the shared one. Arithmetic such as
#: `1.0 - texCoord.y` is content, not this rule's business.
FLIP_PATTERNS: tuple[tuple[str, re.Pattern[str]], ...] = (
    ("a flip-policy uniform", re.compile(r"\b(?:b)?reverseY\b", re.IGNORECASE)),
    ("an inlined clip-to-uv derivation", re.compile(r"\bpos\s*\*\s*0\.5\s*\+\s*0\.5")),
    ("a repeated storage-to-clip flip", re.compile(r"1\.0\s*-\s*\w*uv\w*\.y\s*\*\s*2\.0", re.IGNORECASE)),
)

#: Names that carried the old per-backend direction. They must not come back: a second
#: statement of the convention is how a mixed state becomes legal again.
FORBIDDEN_SYMBOLS: tuple[tuple[str, re.Pattern[str]], ...] = (
    ("a per-backend viewport convention", re.compile(r"\bViewportConventions\b")),
    ("a direction capability flag", re.compile(r"\b(?:scene|screenSpace|fullscreen|offscreen)ReverseY\b")),
    ("a global readback row flip", re.compile(r"\bflipRowsInPlace\b")),
    ("a framebuffer row-order capability", re.compile(r"\bframebufferOriginBottomLeft\b")),
    # glClipControl is the honest way to make GL's NDC zero-to-one, and it is exactly why it must
    # stay out: it exists only in GL 4.5 (macOS stops at 4.1, GLES3/WebGL2 never had it), so a call
    # to it is a backend-specific path that cannot run where this backend claims to.
    ("a clip-control call", re.compile(r"\bglClipControl\b")),
)

#: The window depth range is applied in exactly one place. A second glDepthRange would be a second
#: opinion about what a clip-space z means -- the same failure shape as a second viewport.
DEPTH_RANGE_PATTERN = re.compile(r"\bglDepthRange\b")
DEPTH_RANGE_ALLOWED = ("Engine/Source/Framework/RHI/Backend/OpenGL/GLState.cpp",)

#: The GL vertex-stage flip is the one place a backend may change clip-space Y. Its uniform
#: may only be named by the generator that emits it and the sink that uploads it: a third
#: reader would be a second place that knows about the direction.
VIEWPORT_SIGN_UNIFORM = re.compile(r"\bya_rhi_viewportYSign\b")
VIEWPORT_SIGN_ALLOWED = (
    "Engine/Source/Framework/RHI/ShaderGLSL/Generator.cpp",
    "Engine/Source/Framework/RHI/ShaderGLSL/0_include/RHI/ShaderGLSL/Generator.h",
    "Engine/Source/Framework/RHI/Backend/OpenGL/GLCommandSink.cpp",
)

#: Files that predate the rule. An entry is a promise, not a licence: it is
#: reported as stale once the file stops needing it.
BASELINE: dict[str, str] = {}


def scan_forbidden_text(text: str):
    findings: list[tuple[int, str, str]] = []
    for number, line in enumerate(text.splitlines(), start=1):
        code = line.split("//", 1)[0]
        for what, pattern in FORBIDDEN_SYMBOLS:
            if pattern.search(code):
                findings.append((number, what, line.strip()))
                break
    return findings


def iter_convention_sources(root: Path):
    for base in ("Engine/Source", "Engine/Shader"):
        directory = root / base
        if not directory.is_dir():
            continue
        for path in sorted(directory.rglob("*")):
            if path.suffix in {".h", ".hpp", ".cpp", ".cc", ".inl", ".slang", ".py"}:
                yield path


def iter_sources(root: Path):
    for base in ("Engine/Source/Framework/Render", "Engine/Source/Applications"):
        directory = root / base
        if not directory.is_dir():
            continue
        for path in sorted(directory.rglob("*")):
            if path.suffix in {".h", ".hpp", ".cpp", ".cc", ".inl"}:
                if path.name in {"RenderViewportUtils.h", "RenderingInfoUtils.h"}:
                    continue
                yield path


def iter_shaders(root: Path):
    directory = root / SHADER_ROOT
    if not directory.is_dir():
        return
    for path in sorted(directory.rglob("*.slang")):
        if path.relative_to(root).as_posix() == SHADER_SINGLE_SOURCE:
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


def scan_shader_text(text: str) -> list[tuple[int, str, str]]:
    findings: list[tuple[int, str, str]] = []
    for index, line in enumerate(text.splitlines()):
        stripped = line.strip()
        if stripped.startswith("//") or stripped.startswith("*"):
            continue
        code = line.split("//", 1)[0]
        for what, pattern in FLIP_PATTERNS:
            if pattern.search(code):
                findings.append((index + 1, what, stripped))
                break
    return findings


def selftest() -> int:
    raw = "    cmdBuf.setViewport(0.0f, 0.0f, w, h);"
    raw_scissor = "    cmdBuf.setScissor(0, 0, w, h);"
    exempted = "// viewport-exempt: shadow map is not screen oriented\n    cmdBuf.setViewport(0, 0, w, h);"
    via_bool = "    viewport_detail::apply(*cmdBuf, w, h, true);"
    via_named = "    setGeometryViewport(*cmdBuf, w, h);"
    commented = "    // cmdBuf.setViewport(0.0f, 0.0f, w, h);"
    shader_derivation = "    OUT.uv = pos * 0.5 + 0.5;"
    shader_flag = "        if (uFrame.reverseY != 0) {"
    shader_commented_flag = "    uint y; // reverseY"
    shader_content_flip = "    float2 q = float2(tc.x, 1.0 - tc.y);"
    shader_clean = "    OUT.uv = screenUVFromClipPos(pos);"
    cases = (
        (scan_text(raw), 1, "a raw setViewport is reported"),
        (scan_text(raw_scissor), 1, "a raw setScissor is reported"),
        (scan_text(exempted), 0, "the marker exempts the next line"),
        (scan_text(via_bool), 1, "the bool primitive is reported in a pass"),
        (scan_text(via_named), 0, "a named entry is clean"),
        (scan_text(commented), 0, "a commented-out call is not a finding"),
        (scan_shader_text(shader_derivation), 1, "an inlined derivation in a shader is reported"),
        (scan_shader_text(shader_flag), 1, "a flip-policy uniform in a shader is reported"),
        (scan_shader_text(shader_commented_flag), 0, "a trailing comment is not a finding"),
        (scan_shader_text(shader_content_flip), 0, "a content uv flip is not the convention"),
        (scan_shader_text(shader_clean), 0, "the shared derivation is clean"),
    )
    failed = False
    for findings, expected, description in cases:
        if len(findings) != expected:
            print(f"selftest FAILED: {description} (got {len(findings)}, expected {expected})")
            failed = True
    if failed:
        return 1
    print("selftest OK: reports raw/bool viewports and shader flips, honours the marker")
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
        if findings and relative not in BASELINE:
            offenders[relative] = findings

    shader_offenders: dict[str, list[tuple[int, str, str]]] = {}
    for path in iter_shaders(root):
        relative = path.relative_to(root).as_posix()
        findings = scan_shader_text(path.read_text(encoding="utf-8", errors="ignore"))
        if findings:
            shader_offenders[relative] = findings

    convention_offenders: dict[str, list[tuple[int, str, str]]] = {}
    for path in iter_convention_sources(root):
        relative = path.relative_to(root).as_posix()
        text     = path.read_text(encoding="utf-8", errors="ignore")
        findings = scan_forbidden_text(text)
        if relative not in DEPTH_RANGE_ALLOWED:
            for number, line in enumerate(text.splitlines(), start=1):
                if DEPTH_RANGE_PATTERN.search(line.split("//", 1)[0]):
                    findings.append((number, "a window depth range outside GLState", line.strip()))
                    break
        if relative not in VIEWPORT_SIGN_ALLOWED:
            for number, line in enumerate(text.splitlines(), start=1):
                if VIEWPORT_SIGN_UNIFORM.search(line.split("//", 1)[0]):
                    findings.append((number, "the GL clip-Y uniform outside its two owners", line.strip()))
                    break
        if findings:
            convention_offenders[relative] = findings

    stale = [name for name in BASELINE if not (root / name).exists()]

    if not offenders and not shader_offenders and not convention_offenders and not stale:
        print(f"render viewport convention OK ({len(BASELINE)} baseline entries)")
        return 0

    for relative, findings in sorted(offenders.items()):
        for line, what, text in findings:
            print(f"{relative}:{line}: {what} bypasses {HELPER_HEADER}")
            print(f"    {text}")
    for relative, findings in sorted(shader_offenders.items()):
        for line, what, text in findings:
            print(f"{relative}:{line}: {what} outside {SHADER_SINGLE_SOURCE}")
            print(f"    {text}")
    for relative, findings in sorted(convention_offenders.items()):
        for line, what, text in findings:
            print(f"{relative}:{line}: {what} -- the RHI states this once, not per backend")
            print(f"    {text}")
    for name in stale:
        print(f"{name}: stale BASELINE entry (file is gone or clean) -- remove it")
    if offenders or shader_offenders:
        print()
        if offenders:
            print(f"{sum(len(v) for v in offenders.values())} viewport call(s) in {len(offenders)} file(s) must use one of {ALLOWED_ENTRIES}.")
            print(f"Or mark the line '// {EXEMPT_MARKER} <reason>' when a viewport must be set by hand.")
        if shader_offenders:
            print(f"{sum(len(v) for v in shader_offenders.values())} shader flip(s) in {len(shader_offenders)} file(s).")
            print(f"The only place allowed to flip an axis is {SHADER_SINGLE_SOURCE}.")
    return 1


if __name__ == "__main__":
    sys.exit(main())
