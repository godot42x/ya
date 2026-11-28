#!/usr/bin/env python3
"""Reject suffix-based asset classification in application code.

The rule: "which kind of asset is this file" is answered by the asset type that owns the
format -- AssetTypeDesc::extensions in Core/Common/AssetTypeRegistry.h -- and never by a
suffix literal at a call site. The editor carried a whole second table of them (an opener
registry keyed by ".scene.json"/".lua"/".mat", picker filters, a suffix append), and every
copy could drift from the type it described: ".mat"/".material" were accepted by the opener
table while the material type had always declared ".ya.material.json", and .lua was not a
type at all, so the editor had to decide for itself.

One query replaces all of it:

    AssetTypeRegistry::get().findByPath(path)          -> AssetTypeDesc (refType/resourceType)
    assetTypeExtensions(desc.refType) / assetTypeExtension(desc.refType)  -> the suffix(es)

What is flagged, in Engine/Source/Applications/**/*.{h,cpp}: a string literal shaped like an
extension (".lua", ".scene.json", ".json" -- a leading dot and dot-separated alphanumeric
parts) that appears in a CLASSIFICATION CONTEXT:

  * a suffix test          path.ends_with(".lua"), name.endsWith(".json")
  * a suffix compare       stem.compare(size - 5, 5, ".json")
  * a comparison           entry.path().extension() != ".yaproject"
  * a switch label         case ".mat":
  * an extension list      {".lua"}, {".scene.json", ".json"} -- a brace list whose items
                           are all string literals and at least one is extension-shaped
  * an opener              registerOpener(".png", ...)
  * an extension/suffix    request.saveAsExtension = ".yaui.json"  (the line names an
    assignment             extension or a suffix and carries the literal)

An extension-shaped literal that none of those cover (a banner path, a log format string with
a separator, a filename the code builds and never classifies) is not a type decision and is
not flagged; the contexts above are what this rule can judge.

A place that really must spell one out says so on the spot, on the same line or the line
above it:

    // asset-type-waiver: strips a typed .json before appending the material type's extension

The reason has to name the type/registry fact (or say why this is not one); an empty or
placeholder reason is a finding, because a waiver nobody had to justify is a disabled rule.
There is deliberately no allow-list for "harmless" suffixes such as .json: the exemption is
the waiver, and it carries a reason a reviewer can reject.

Limits, stated so nobody reads more into a green: the literal has to sit on the same line as
its context (this tree keeps it there), and a brace list mixing extensions with non-literal
items is not recognised as a list.

Usage:
    uv run --python 3.12 python -m ya_tools.checks.check_asset_extensions [--root <workspace>]
    uv run --python 3.12 python -m ya_tools.checks.check_asset_extensions --self-test
"""

from __future__ import annotations

import argparse
import re
from pathlib import Path

from ya_tools.paths import REPO_ROOT  # the one path authority
from ya_tools import launch  # the one place this tooling records a child process

SCANNED_ROOT = "Engine/Source/Applications/"
SCANNED_SUFFIXES = (".h", ".cpp")
WAIVER = "asset-type-waiver:"
#: The waiver reason must say which registry/type fact makes the literal acceptable, or why it
#: is not a type decision at all. Deliberately broad ("you explained it", not "you used our
#: word"); a reason that is merely a shrug does not pass.
WAIVER_KEYWORDS = ("注册表", "类型", "判定", "资源名", "文件名", "registry", "type", "asset")

#: An extension-shaped literal: a leading dot and dot-separated alphanumeric parts. Paths
#: ("Content/hero.png"), names ("Editor.json") and prose are excluded by shape.
EXTENSION_LITERAL = re.compile(r"^\.[A-Za-z0-9]+(?:\.[A-Za-z0-9]+)*$")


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


def enclosing_brace_interior(line_text: str, position: int) -> str | None:
    """The text between the innermost braces on this line that enclose `position`."""
    open_index = line_text.rfind("{", 0, position)
    if open_index < 0:
        return None
    close_index = line_text.find("}", position)
    if close_index < 0:
        return None
    return line_text[open_index + 1 : close_index]


def is_extension_list_item(line_text: str, position: int) -> bool:
    """True when the literal sits in a brace list of string literals.

    An extension filter is written as a list of suffix literals ({".lua"},
    {".scene.json", ".json"}). The list is recognised by its shape -- every item is a string
    literal, at least one is extension-shaped -- so a label/value table is not mistaken for one.
    """
    interior = enclosing_brace_interior(line_text, position)
    if interior is None:
        return False
    items = [item.strip() for item in interior.split(",")]
    if not items:
        return False
    if not all(re.fullmatch(r'"[^"\\]*"', item) for item in items):
        return False
    return any(EXTENSION_LITERAL.match(item[1:-1]) for item in items)


def classification_context(line_text: str, literal: str) -> str | None:
    """The classification context this line puts the literal in, or None.

    Line-scoped on purpose: this tree keeps a literal on the same line as the call that
    classifies it, and a line-scoped rule cannot silently match a literal in the next block.
    """
    quoted = '"' + literal + '"'
    if quoted not in line_text:
        return None
    if "registerOpener(" in line_text:
        return "opener registration"
    if "ends_with(" in line_text or "endsWith(" in line_text:
        return "suffix test"
    if re.search(r"\bcase\s+" + re.escape(quoted), line_text):
        return "switch label"
    if "compare(" in line_text:
        return "suffix compare"
    if "==" in line_text or "!=" in line_text:
        return "extension comparison"
    if re.search(r"(?i)extension|suffix", line_text):
        return "extension/suffix assignment"
    position = line_text.find(quoted)
    if is_extension_list_item(line_text, position + len(literal)):
        return "extension list"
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
    """Findings, classification literals seen, and literals accepted by a waiver."""
    findings: list[str] = []
    hits = 0
    waived = 0
    lines = text.splitlines()
    for line_number, literal in literals_outside_comments(text):
        if not EXTENSION_LITERAL.match(literal):
            continue
        line_text = lines[line_number - 1]
        context = classification_context(line_text, literal)
        if context is None:
            continue
        hits += 1
        reason = waiver_reason(lines, line_number - 1)
        if reason is None:
            findings.append(
                f'{rel}:{line_number}: extension literal "{literal}" in a classification'
                f" context ({context})"
                " -- the asset type that owns the format declares this suffix; ask"
                " AssetTypeRegistry (findByPath / assetTypeExtension) instead of spelling it"
            )
            continue
        if any(word in reason.lower() for word in WAIVER_KEYWORDS):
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
        # label, source, expected findings, expected classification literals
        ("known-good", "return AssetTypeRegistry::get().findByPath(path).has_value();\n", 0, 0),
        ("known-good-type", "return assetTypeExtension(type_index_v<LuaScriptAssetRef>);\n", 0, 0),
        ("known-bad-ends-with", 'return path.ends_with(".lua");\n', 1, 1),
        ("known-bad-compare", 'return stem.compare(stem.size() - 5, 5, ".json") == 0;\n', 1, 1),
        ("known-bad-equality", 'return entry.path().extension() != ".yaproject";\n', 1, 1),
        ("known-bad-opener", 'registry.registerOpener(".png", opener);\n', 1, 1),
        ("known-bad-list", 'request.extensions = {".lua"};\n', 1, 1),
        ("known-bad-list-multi", 'for (const char* suffix : {".scene.json", ".json"}) {\n', 2, 2),
        ("known-bad-assignment", 'request.saveAsExtension = ".yaui.json";\n', 1, 1),
        ("waived-good",
         "// asset-type-waiver: the project descriptor is not an asset type; its suffix is a"
         " file-name fact\n"
         'return entry.path().extension() != ".yaproject";\n', 0, 1),
        ("waived-empty", '// asset-type-waiver:\nreturn path.ends_with(".png");\n', 1, 1),
        ("waived-placeholder", '// asset-type-waiver: TODO\nreturn path.ends_with(".dds");\n', 1, 1),
        ("comment-only", "// a .lua suffix used to decide the type\n", 0, 0),
        ("concrete-path", 'const char* banner = "Engine/Content/Branding/ya-icon.png";\n', 0, 0),
        ("log-format", 'YA_CORE_WARN("cannot read {}.json", path);\n', 0, 0),
        ("label-table", 'const char* pair[] = {"title", "body"};\n', 0, 0),
    )
    failures = 0
    for label, source, expected_findings, expected_hits in cases:
        findings, hits, waived = scan_text("selftest.cpp", source)
        ok = len(findings) == expected_findings and hits == expected_hits
        print(
            f"{label}: {'ok' if ok else 'WRONG'}"
            f" (findings {len(findings)}/{expected_findings}, classification literals"
            f" {hits}/{expected_hits}, waived {waived})"
        )
        if not ok:
            for finding in findings:
                print(f"  {finding}")
            failures += 1

    # A red that does not say which literal it saw, and which context made it one, sends the
    # reader to the wrong line.
    bad_findings, _, _ = scan_text("selftest.cpp", 'return path.ends_with(".lua");\n')
    if not bad_findings or '".lua"' not in bad_findings[0] or "suffix test" not in bad_findings[0]:
        print(f"known-bad message does not name the literal and context: {bad_findings}")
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
        f" {literals} classification extension literal(s), {waived} waived"
    )
    if findings:
        print(
            "\nfix: ask the type instead of spelling it --"
            " AssetTypeRegistry::get().findByPath(path) returns the AssetTypeDesc, and"
            " findByRefType / assetTypeExtension compare against and read a type; a literal that"
            " is not a type decision takes '// asset-type-waiver: <which registry/type fact>'."
            " See Core/Common/AssetTypeRegistry.h."
        )
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
