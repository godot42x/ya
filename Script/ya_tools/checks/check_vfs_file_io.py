#!/usr/bin/env python3
"""Only the wrapper layer may touch physical paths.

Paths in this engine are not plain strings: they may spell a mount (`Content:...`),
a path relative to the working root, or a packaged path that must stay inside the
package root. `VirtualFileSystem::translatePath` is the one place those rules live,
and `VirtualFileSystem::saveToFile` applies them to writes.

Every other kind of call that can reach a physical path defeats that: a raw stream,
a C handle, a `std::filesystem` mutation, and any third-party library that takes a
filename (stb_image_write can only be handed a physical path, so it must be handed
one produced by `translatePath`, not by the caller). Each of those turns the VFS
into a suggestion and can silently write outside the package.

So the rule is layered:

- `OWNERS` are the files whose job *is* the physical layer (the wrapper, the platform
  primitives under it, process-level sinks such as logs/traces/bench artifacts, module
  bootstrap that runs before any mount exists, and the single image-encoder owner).
- `BASELINE` is debt that predates the rule. Entries only ever leave this list.
- Everything else must go through the VFS, or say on the line above why it cannot:
  `// vfs-exempt: <reason>`.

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

#: Tokens that reach a physical path. Each one can silently ignore a mount name, a
#: relative root, or the package boundary.
PATTERNS: tuple[tuple[str, re.Pattern[str]], ...] = (
    ("raw write stream", re.compile(r"\bstd::ofstream\b")),
    ("raw read stream", re.compile(r"\bstd::ifstream\b")),
    ("raw read/write stream", re.compile(r"\bstd::fstream\b")),
    ("C file handle", re.compile(r"\bfopen\s*\(")),
    ("directory creation", re.compile(r"\bstd::filesystem::create_director(y|ies)\b")),
    ("file removal", re.compile(r"\bstd::filesystem::remove(_all)?\s*\(")),
    ("file rename", re.compile(r"\bstd::filesystem::rename\s*\(")),
    ("file copy", re.compile(r"\bstd::filesystem::copy(_file|_symlink)?\s*\(")),
    # stb's filename API only: the *\_to_mem / *\_to_func / *\_from_memory forms hand
    # over and take back memory, which is exactly the shape this rule wants.
    ("stb image write", re.compile(r"\bstbi_write_(?!\w+_to_(?:mem|func))\w+\s*\(")),
    # The *_from_memory readers decode bytes already in hand (the shape this rule wants), so they are not a bypass.
    ("stb image read", re.compile(r"\bstbi_load(?:f)?(?!\w*_from_memory)\w*\s*\(")),
    # stb_vorbis spells its file entry points the same way: they open a narrow
    # fopen() and decode straight from it. The _memory forms take the bytes.
    ("stb vorbis read", re.compile(r"\bstb_vorbis_(?:decode|open)_filename\s*\(|\bstb_vorbis_open_file\s*\(")),
)

#: Probing is reported, never failed: `exists` on a path that came out of
#: `translatePath` is how you ask about a resolved location, and a regex cannot tell
#: that apart from an un-translated one. Writes and raw opens above can escape the
#: package, so those fail the check.
PROBE_PATTERNS: tuple[tuple[str, re.Pattern[str]], ...] = (
    ("path probe", re.compile(r"\bstd::filesystem::exists\s*\(")),
    ("directory probe", re.compile(r"\bstd::filesystem::is_directory\s*\(")),
)

#: Files whose responsibility *is* the physical layer. A new entry needs a reason
#: that names the layer, not "it was easier here".
OWNERS: dict[str, str] = {
    "Engine/Source/Framework/Core/System/VirtualFileSystem.cpp": "the wrapper itself: the one place bytes reach a file",
    "Engine/Source/Framework/Core/0_include/Core/System/VirtualFileSystem.h": "the wrapper's inline helpers",
    "Engine/Source/Framework/Core/Os/File.cpp": "platform file primitive the wrapper is built on",
    "Engine/Source/Framework/Core/Os/OsProcessLock.cpp": "process lock files are physical by definition",
    "Engine/Source/Framework/Core/Os/InstanceRegistry.cpp": "per-user instance records, outside any mount",
    "Engine/Source/Framework/Core/Os/OsMemory.cpp": "reads /proc, not engine IO",
    "Engine/Source/Framework/Core/Log.cpp": "log sink",
    "Engine/Source/Framework/Core/Profiling/Instrumentor.cpp": "trace output sink",
    "Engine/Source/Framework/RHI/Backend/Vulkan/0_include/RHI/Backend/Vulkan/PipelineCacheStore.h": "pipeline cache blob sink: driver-derived bytes keyed by the driver UUID",
    "Engine/Source/Framework/Core/0_include/Core/Profiling/Instrumentor.h": "trace output sink",
    "Engine/Source/Framework/Core/Profiling/BenchSummary.cpp": "bench artifact sink",
    "Engine/Source/Framework/Core/Profiling/BenchmarkConfig.cpp": "bench config read",
    "Engine/Source/Framework/Core/Debug/RenderDocCapture.cpp": "RenderDoc's API takes physical paths",
    "Engine/Source/Framework/App/Module/ProjectDescriptor.cpp": "locates the project before any mount exists",
    "Engine/Source/Framework/App/Module/PluginDescriptor.cpp": "module bootstrap, before mounts",
    "Engine/Source/Framework/App/Module/ModuleManifest.cpp": "module bootstrap, before mounts",
}

#: Debt that predates the rule and cannot convert in one change. Keep the reasons
#: concrete: an entry here is a promise someone converts it, not a licence.
BASELINE: dict[str, str] = {
    "Engine/Source/Framework/RHI/Shader.cpp":
        "shader source/includer read; converts to a VFS read",
    "Engine/Source/Framework/GUI/Host/GUIAppHost.cpp":
        "automation artifact paths arrive physical from the client; route through the VFS",
    "Engine/Source/Framework/Resource/Core/Tooling/AssetOperations.cpp":
        "tooling moves files between directories; converts to VFS operations",
    "Engine/Source/Framework/Resource/Core/Material/MaterialDocument.cpp":
        "creates the directory before a VFS asset write",
    "Engine/Source/Framework/Resource/Core/Meta/AssetMeta.cpp":
        "creates the meta directory before a VFS asset write",
    "Engine/Source/Framework/App/Control/BmpDiff.cpp":
        "writes BMP diffs; converts to the image writer owner",
    "Engine/Source/Applications/GameEditor/UI/Dock/EditorLayoutLibrary.cpp":
        "editor layout files are physical per-user paths, not mounted assets",
    "Engine/Source/Applications/GameEditor/UI/Ops/EditorPrefabOps.cpp":
        "creates the directory before a VFS asset write",
}


def iter_sources(root: Path):
    source = root / "Engine/Source"
    for path in sorted(source.rglob("*")):
        if path.suffix in {".h", ".hpp", ".cpp", ".cc", ".inl"}:
            yield path


def scan_probes(text: str) -> int:
    """How many resolved-path probes a file makes; reported, not failed."""
    lines = text.splitlines()
    count = 0
    for index, line in enumerate(lines):
        stripped = line.strip()
        if stripped.startswith("//") or stripped.startswith("*"):
            continue
        if index > 0 and EXEMPT_MARKER in lines[index - 1]:
            continue
        if any(pattern.search(line) for _, pattern in PROBE_PATTERNS):
            count += 1
    return count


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
    stb_path = 'stbi_write_png(path, w, h, 4, data, stride);'
    stb_mem = "stbi_write_png_to_func(append, &buf, w, h, 4, data, stride);"
    stbi_read_path = 'stbi_load(path.c_str(), &w, &h, &ch, 4);'
    stbi_read_path_hdr = 'float* p = stbi_loadf(path.c_str(), &w, &h, &ch, 4);'
    stbi_read_mem = 'stbi_uc* p = stbi_load_from_memory(bytes.data(), n, &w, &h, &ch, 4);'
    stbi_read_mem_hdr = 'float* p = stbi_loadf_from_memory(bytes.data(), n, &w, &h, &ch, 4);'
    vorbis_path = 'stb_vorbis_decode_filename(path.c_str(), &channels, &freq, &decoded);'
    vorbis_mem = "stb_vorbis_decode_memory(bytes.data(), size, &channels, &freq, &decoded);"
    cases = (
        (scan_text(offending), 1, "a raw stream is reported"),
        (scan_text(exempted), 0, "the marker exempts the next line"),
        (scan_text(vfs_ok), 0, "a VFS call is clean"),
        (scan_text(stb_path), 1, "stb's filename writer is reported"),
        (scan_text(stb_mem), 0, "stb's memory writer is not"),
        (scan_text(stbi_read_path), 1, "stb's filename reader is reported"),
        (scan_text(stbi_read_path_hdr), 1, "stb's filename HDR reader is reported"),
        (scan_text(stbi_read_mem), 0, "stb's memory reader is not"),
        (scan_text(stbi_read_mem_hdr), 0, "stb's memory HDR reader is not"),
        (scan_text(vorbis_path), 1, "stb_vorbis's filename decoder is reported"),
        (scan_text(vorbis_mem), 0, "stb_vorbis's memory decoder is not"),
    )
    for findings, expected, description in cases:
        if len(findings) != expected:
            print(f"selftest FAILED: {description} (got {len(findings)})")
            return 1
    print("selftest OK: flags raw streams and stb's filename APIs (image and vorbis), honours the marker,"
          " ignores VFS and memory-decoding calls")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=REPO_ROOT)
    parser.add_argument("--selftest", action="store_true")
    args = parser.parse_args()
    if args.selftest:
        return selftest()

    root = args.root
    findings: dict[str, list[str]] = {}
    for path in iter_sources(root):
        relative = path.relative_to(root).as_posix()
        if relative in OWNERS or relative in BASELINE:
            continue
        hits = scan_text(path.read_text(errors="ignore"))
        if hits:
            findings[relative] = [f"{relative}:{line}: {what} bypasses the VirtualFileSystem: {source}"
                                  for line, what, source in hits]

    # Owners and baselined files are re-scanned: a file that no longer bypasses the
    # VFS is reported, so both lists only ever shrink.
    # Owners are allowed to be clean (the allowance is structural); a baseline entry
    # that stopped bypassing the VFS is debt that got paid and must leave the list.
    stale = []
    for relative in OWNERS:
        if not (root / relative).is_file():
            stale.append(f"{relative}: listed as an owner but missing")
    for relative in BASELINE:
        path = root / relative
        if not path.is_file():
            stale.append(f"{relative}: listed but missing")
        elif not scan_text(path.read_text(errors="ignore")):
            stale.append(f"{relative}: no longer bypasses the VFS -- remove it from the list")

    for lines in findings.values():
        for line in lines:
            print(line)
    for line in stale:
        print(f"STALE    {line}")

    if findings or stale:
        if findings:
            print(f"\n{len(findings)} file(s) reach a physical path outside the wrapper:"
                  "\n  route them through VirtualFileSystem (translatePath/saveToFile/readFileToString)"
                  "\n  or, when a third-party API only takes a filename, through the owner that"
                  "\n  translates first (e.g. GameRuntime/Automation/ImageFileWriter)."
                  "\n  A line that genuinely cannot says why above it: // vfs-exempt: <reason>")
        if stale:
            print("\nThe OWNERS/BASELINE lists above have entries that no longer apply.")
        return 1

    probes = sum(scan_probes(path.read_text(errors="ignore")) for path in iter_sources(root))
    print(f"vfs-file-io: {len(OWNERS)} owner(s), {len(BASELINE)} baselined file(s), no new bypasses"
          f" ({probes} resolved-path probe(s) reported, not failed)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
