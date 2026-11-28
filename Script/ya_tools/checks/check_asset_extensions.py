#!/usr/bin/env python3
"""Reject hand-written media-extension literals in application code.

The rule: "which asset type is this file" is answered by the asset type that owns the
format -- AssetTypeDesc::extensions in Core/Common/AssetTypeRegistry.h -- and never by a
copy of the extension list at a call site. The editor carried two of those copies and both
had drifted from the types they described:

  * a texture list that stopped at .hdr, so .dds / .ktx / .ktx2 files were not textures in
    the content browser;
  * an audio .ogg that no asset type declared at all.

The fix is one query:

    AssetTypeRegistry::get().findByPath(path)  ->  AssetTypeDesc (refType / resourceType)

What is flagged, in Engine/Source/Applications/**/*.{h,cpp}: a string literal that names a
media file by extension and carries no directory separator -- an extension-table entry or a
suffix test (".png", "hero.dds", "frame_{:05d}.png"). A literal with a separator is a
reference to ONE concrete file ("TestTextures/face.png", a banner), not a type table, so it
is not flagged.

A place that really must spell one out says so on the spot, on the same line or the line
above it:

    // asset-type-waiver: icon resource name, not a file-type decision

The reason has to name the registry/type fact (or say why this is not one); an empty or
placeholder reason is a finding, because a waiver nobody had to justify is a disabled rule.

Usage:
    uv run --python 3.12 python -m ya_tools.checks.check_asset_extensions [--root <workspace>]
    uv run --python 3.12 python -m ya_tools.checks.check_asset_extensions --self-test
"""

from __future__ import annotations

import argparse
from pathlib import Path

from ya_tools.paths import REPO_ROOT  # the one path authority
from ya_tools import launch  # the one place this tooling records a child process

SCANNED_ROOT = "Engine/Source/Applications/"
SCANNED_SUFFIXES = (".h", ".cpp")
WAIVER = "asset-type-waiver:"
#: The waiver reason must say which registry/type fact makes the literal acceptable. This
#: list is the machine-checkable part of "empty reasons are red"; it is deliberately broad
#: (the point is "you explained it", not "you used our word").
WAIVER_KEYWORDS = ("注册表", "类型", "判定", "资源名", "registry", "type", "asset")

MEDIA_EXTENSIONS = (
    "png", "jpg", "jpeg", "tga", "bmp", "dds", "hdr", "ktx", "ktx2",
    "ogg", "wav", "mp3", "flac",
    "gltf", "glb", "fbx", "obj", "dae",
)


def literals_outside_comments(text: str) -> list[tuple[int, str]]:
    """Every string literal with its 1-based line, skipping comments and char literals.

    Comments are skipped because a comment mentioning an extension is documentation, not a
    type table; char literals are skipped so a quoted slash cannot open a line comment.
    """
    literals: list[tuple[int, str]] = []
    size = len(text)
    index = 0
    line = 1
    in_block_comment = False
    while index < size:
        char = text[index]
        if char == "\n":
            line += 1
            index += 1
            continue
        if in_block_comment:
            if text.startswith("*/", index):
                in_block_comment = False
                index += 2
            else:
                index += 1
            continue
        if text.startswith("//", index):
            newline = text.find("\n", index)
            index = size if newline < 0 else newline
            continue
        if text.startswith("/*", index):
            in_block_comment = True
            index += 2
            continue
        if char == "'" and not (index > 0 and text[index - 1].isalnum()):
            # A char literal is not a string; a digit separator (1'000) has an alnum
            # before the quote and falls through as ordinary text.
            end = text.find("'", index + 1, min(size, index + 6))
            if end >= 0:
                index = end + 1
                continue
        if char == '"':
            end = index + 1
            body: list[str] = []
            while end < size and text[end] != '"' and text[end] != "\n":
                if text[end] == "\\" and end + 1 < size:
                    body.append(text[end : end + 2])
                    end += 2
                    continue
                body.append(text[end])
                end += 1
            literals.append((line, "".join(body)))
            index = end + 1 if end < size and text[end] == '"' else end
            continue
        index += 1
    return literals


def media_extension(literal: str) -> str | None:
    """The media extension this literal names, or None when it names no media file.

    A literal carrying a path separator is a reference to one concrete file, not a type
    table: no copied extension list is made of full paths.
    """
    if "/" in literal or "\\" in literal:
        return None
    lowered = literal.lower()
    for extension in MEDIA_EXTENSIONS:
        if lowered.endswith("." + extension):
            return "." + extension
    return None


def waiver_reason(lines: list[str], index: int) -> str | None:
    """The waiver reason on this line or the one above it; None when there is no waiver."""
    for probe in (index, index - 1):
        if not 0 <= probe < len(lines):
            continue
        marker = lines[probe].find(WAIVER)
        if marker >= 0:
            return lines[probe][marker + len(WAIVER) :].strip()
    return None


def scan_text(rel: str, text: str) -> tuple[list[str], int, int]:
    """Findings, media literals seen, and literals accepted by a waiver."""
    findings: list[str] = []
    hits = 0
    waived = 0
    lines = text.splitlines()
    for line_number, literal in literals_outside_comments(text):
        if media_extension(literal) is None:
            continue
        hits += 1
        reason = waiver_reason(lines, line_number - 1)
        if reason is None:
            findings.append(
                f'{rel}:{line_number}: media extension literal "{literal}" -- the asset type'
                " registry owns this table, not a call-site copy"
            )
            continue
        if reason and any(word in reason.lower() for word in WAIVER_KEYWORDS):
            waived += 1
            continue
        findings.append(
            f"{rel}:{line_number}: asset-type-waiver reason is not a justification"
            f" ({reason!r}) -- say which registry/type fact makes this literal acceptable"
        )
    return findings, hits, waived


def tracked_paths(root: Path) -> list[str]:
    result = launch.probe(
        ["git", "-C", str(root), "ls-files", "-z"],
        check=True,
        capture_output=True,
    )
    return [path for path in result.stdout.split("\0") if path]


def self_test() -> int:
    # Two-way, and each direction has its own reason: a checker nobody has seen go red is
    # not a checker, and one that ignores its own exemption is a wall nobody can maintain.
    cases = (
        # label, source, expected findings, expected media literals
        ("known-good", "return AssetTypeRegistry::get().findByPath(path).has_value();\n", 0, 0),
        ("known-bad", 'return path.ends_with(".png");\n', 1, 1),
        ("waived-good",
         "// asset-type-waiver: icon resource name, not a file-type decision\n"
         'return path.ends_with(".obj");\n', 0, 1),
        ("waived-empty", '// asset-type-waiver:\nreturn path.ends_with(".png");\n', 1, 1),
        ("waived-placeholder", '// asset-type-waiver: TODO\nreturn path.ends_with(".dds");\n', 1, 1),
        ("comment-only", "// a .png suffix used to decide the type\n", 0, 0),
        ("concrete-path", 'const char* banner = "Engine/Content/Branding/ya-icon.png";\n', 0, 0),
    )
    failures = 0
    for label, source, expected_findings, expected_hits in cases:
        findings, hits, waived = scan_text("selftest.cpp", source)
        ok = len(findings) == expected_findings and hits == expected_hits
        print(
            f"{label}: {'ok' if ok else 'WRONG'}"
            f" (findings {len(findings)}/{expected_findings}, literals {hits}/{expected_hits},"
            f" waived {waived})"
        )
        if not ok:
            for finding in findings:
                print(f"  {finding}")
            failures += 1

    # A red that does not say which literal it saw sends the reader to the wrong line.
    bad_findings, _, _ = scan_text("selftest.cpp", 'return path.ends_with(".png");\n')
    if not bad_findings or '".png"' not in bad_findings[0]:
        print(f"known-bad message does not name the literal: {bad_findings}")
        failures += 1

    print(f"self-test: {len(cases)} case(s), {failures} wrong")
    return 0 if failures == 0 else 1


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=REPO_ROOT)
    parser.add_argument("--self-test", action="store_true")
    args = parser.parse_args()
    if args.self_test:
        return self_test()

    paths = [
        path
        for path in tracked_paths(args.root)
        if path.startswith(SCANNED_ROOT) and path.endswith(SCANNED_SUFFIXES)
    ]
    findings: list[str] = []
    literals = 0
    waived = 0
    for rel in paths:
        try:
            text = (args.root / rel).read_text(encoding="utf-8", errors="ignore")
        except OSError:
            continue
        found, hits, accepted = scan_text(rel, text)
        findings.extend(found)
        literals += hits
        waived += accepted

    for finding in findings:
        print(finding)
    print(
        f"scanned {len(paths)} file(s) under {SCANNED_ROOT},"
        f" {literals} media extension literal(s), {waived} waived"
    )
    if findings:
        print(
            "\nfix: ask the type instead of spelling it --"
            " AssetTypeRegistry::get().findByPath(path) returns the AssetTypeDesc, and"
            " findByRefType/findByResourceType compare against a type; a literal that is not"
            " a type decision takes '// asset-type-waiver: <which registry/type fact>'. See"
            " Core/Common/AssetTypeRegistry.h."
        )
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
