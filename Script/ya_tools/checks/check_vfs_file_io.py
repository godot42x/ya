#!/usr/bin/env python3
"""No application code may write the filesystem directly.

Paths in this engine are not plain strings: they may spell a mount (`Content:...`),
a path relative to the working root, or a packaged path that must stay inside the
package root. `VirtualFileSystem::translatePath` is the one place those rules live,
and `VirtualFileSystem::saveToFile` applies them to writes. A raw `std::ofstream`,
`std::ifstream`, `fopen` or `std::filesystem::create_directories` in an application
skips every one of them -- the file lands somewhere else, or outside the package.

`Engine/Source/Framework/Core` is exempt by construction: that is where the
filesystem itself is implemented. Everything under `Engine/Source/Applications`
must go through the VFS.

A file that genuinely cannot (a third-party encoder that only accepts a physical
path) says so on the line above: `// vfs-exempt: <reason>`. The BASELINE below holds
files that predate the rule; an entry that no longer needs it is reported as stale,
so the list only ever shrinks.

Usage:
    uv run --python 3.12 python -m ya_tools.checks.check_vfs_file_io [--root DIR] [--selftest]
"""

from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

from ya_tools.paths import REPO_ROOT

EXEMPT_MARKER = "vfs-exempt:"

#: Tokens that bypass the VirtualFileSystem. Each one can silently ignore a mount
#: name, a relative root, or the package boundary.
PATTERNS: tuple[tuple[str, re.Pattern[str]], ...] = (
    ("raw write stream", re.compile(r"\bstd::ofstream\b")),
    ("raw read stream", re.compile(r"\bstd::ifstream\b")),
    ("raw read/write stream", re.compile(r"\bstd::fstream\b")),
    ("C file handle", re.compile(r"\bfopen\s*\(")),
    ("directory creation", re.compile(r"\bstd::filesystem::create_directories\b")),
    ("file removal", re.compile(r"\bstd::filesystem::remove\s*\(")),
)

#: Files that predate this rule and cannot convert yet. Keep the reasons concrete:
#: an entry here is a promise someone converts it, not a licence.
BASELINE: dict[str, str] = {
    "Engine/Source/Applications/GameEditor/0_include/GameEditor/Resource/AssetFile.h":
        "binary asset writer predates the rule; converts to a buffer + saveToFile",
    "Engine/Source/Applications/GameEditor/UI/Dock/EditorLayoutLibrary.cpp":
        "editor layout files are physical per-user paths, not mounted assets",
    "Engine/Source/Applications/GameEditor/UI/Ops/EditorPrefabOps.cpp":
        "creates the directory before a VFS asset write",
    "Engine/Source/Applications/GameRuntime/Automation/AppScreenshotCapture.cpp":
        "stb_image_write only accepts a physical path",
}


def iter_sources(root: Path):
    applications = root / "Engine/Source/Applications"
    for path in sorted(applications.rglob("*")):
        if path.suffix in {".h", ".hpp", ".cpp", ".cc", ".inl"}:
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
    offending = "void f() { std::ofstream out(path); }"
    exempted = "// vfs-exempt: stb_image_write wants a physical path\nstd::ofstream out(path);"
    vfs_ok = "vfs->saveToFile(path, data);"
    cases = (
        (scan_text(offending), 1, "a raw stream is reported"),
        (scan_text(exempted), 0, "the marker exempts the next line"),
        (scan_text(vfs_ok), 0, "a VFS call is clean"),
    )
    for findings, expected, description in cases:
        if len(findings) != expected:
            print(f"selftest FAILED: {description} (got {len(findings)})")
            return 1
    print("selftest OK: flags a raw stream, honours the marker, ignores a VFS call")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=REPO_ROOT)
    parser.add_argument("--selftest", action="store_true")
    args = parser.parse_args()
    if args.selftest:
        return selftest()

    findings: list[str] = []
    seen: set[str] = set()
    for path in iter_sources(args.root):
        relative = path.relative_to(args.root).as_posix()
        hits = scan_text(path.read_text(encoding="utf-8", errors="replace"))
        if not hits:
            continue
        seen.add(relative)
        if relative in BASELINE:
            continue
        for line, what, source in hits:
            findings.append(f"{relative}:{line}: {what} bypasses the VirtualFileSystem: {source}")

    stale = sorted(name for name in BASELINE if name not in seen)

    for finding in findings:
        print(finding)
    for name in stale:
        print(f"{name}: baseline entry is stale -- it no longer bypasses the VFS, remove it")

    if findings or stale:
        print()
        print(
            "Route file access through VirtualFileSystem (translatePath, saveToFile, "
            "readFileToString). If a physical path is unavoidable, say why on the "
            "line above with `// vfs-exempt: <reason>`."
        )
        return 1
    print(f"vfs-file-io: {len(seen)} baselined file(s), no new bypasses")
    return 0


if __name__ == "__main__":
    sys.exit(main())