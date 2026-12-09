#!/usr/bin/env python3
"""A portable public header must not include a vendor SDK header.

Why: `RHI/Shader.h` included `<spirv_cross/spirv_cross.hpp>` and carried
`spirv_cross::ShaderResources` / `spirv_cross::SPIRType` in its public interface. Every
translation unit that only wanted a descriptor layout compiled the whole cross-compiler, and
the RHI could not drop the dependency while that field existed. Nothing outside the RHI read
those types -- the cost was paid for nobody.

The rule is scoped by directory, not by opinion: a header under `Backend/<name>/` is that
backend's own interface and may show vendor types (a Vulkan header that hides VkBuffer cannot
be used). Every other header under `*/0_include/**` is portable interface: it may forward-declare
a vendor type but must not include the SDK header.

Usage: uv run --python 3.12 python -m ya_tools.checks.check_public_header_boundaries [--self-test]
"""

from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

from ya_tools.paths import REPO_ROOT

REPO = REPO_ROOT
SOURCE_ROOT = REPO / "Engine" / "Source"

#: Vendor headers that only a leaf implementation, or that vendor's own backend, may include.
VENDOR_INCLUDE = re.compile(
    r"#\s*include\s*[<\"](?P<header>(?:spirv_cross|slang|vulkan|volk|GL|GLES|glad|glfw|SDL)[^>\"]*)[>\"]"
)


def is_backend_header(relative: Path) -> bool:
    """`.../Backend/<name>/0_include/...` is that backend's own interface."""
    parts = relative.parts
    return "Backend" in parts


def scan_text(text: str, label: str, backend: bool) -> list[str]:
    if backend:
        return []
    findings: list[str] = []
    for lineno, line in enumerate(text.splitlines(), start=1):
        stripped = line.lstrip()
        if stripped.startswith("//") or stripped.startswith("/*") or stripped.startswith("*"):
            continue
        match = VENDOR_INCLUDE.search(line)
        if match is None:
            continue
        findings.append(
            f"{label}:{lineno}: portable public header includes a vendor header "
            f"({match.group('header')}); forward-declare it, or move the type into a private header"
        )
    return findings


def public_headers() -> list[Path]:
    headers: list[Path] = []
    for path in sorted(SOURCE_ROOT.rglob("*")):
        if not path.is_file() or path.suffix not in (".h", ".hpp"):
            continue
        parts = path.relative_to(SOURCE_ROOT).parts
        if "0_include" not in parts:
            continue
        headers.append(path)
    return headers


def scan_repository() -> list[str]:
    findings: list[str] = []
    for path in public_headers():
        relative = path.relative_to(SOURCE_ROOT)
        try:
            text = path.read_text(encoding="utf-8", errors="ignore")
        except OSError:
            continue
        findings.extend(scan_text(text, str(path.relative_to(REPO)), is_backend_header(relative)))
    return findings


def self_test() -> int:
    cases = [
        ("portable header including a vendor header", "RHI/0_include/RHI/Shader.h",
         "#include <spirv_cross/spirv_cross.hpp>\n", 1),
        ("portable header forward-declaring instead", "RHI/0_include/RHI/Shader.h",
         "struct spirv_cross_shader_resources;\n", 0),
        ("vendor backend header showing its own types", "Backend/Vulkan/0_include/VulkanImage.h",
         "#include <vulkan/vulkan.h>\n", 0),
        ("a comment mentioning the include is prose", "RHI/0_include/RHI/Shader.h",
         "// once included <spirv_cross/spirv_cross.hpp> here\n", 0),
        ("a vendor header outside any comment still counts", "Core/0_include/Core/Probe.h",
         "  #include <slang/slang.h>\n", 1),
    ]
    failures = 0
    for label, path, text, expected in cases:
        backend = "Backend" in Path(path).parts
        found = len(scan_text(text, path, backend))
        if found != expected:
            failures += 1
            print(f"FAIL self-test {label}: expected {expected}, got {found}")
        else:
            print(f"ok   self-test {label}")
    return 1 if failures else 0


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--self-test", action="store_true")
    args = parser.parse_args()
    if args.self_test:
        return self_test()

    findings = scan_repository()
    for finding in findings:
        print(finding)
    if findings:
        print(f"{len(findings)} portable public header(s) include a vendor SDK header")
        return 1
    print(f"no portable public header includes a vendor SDK header ({len(public_headers())} headers scanned)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
