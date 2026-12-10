#!/usr/bin/env python3
"""Mutable process-global state must not own objects without a stated lifetime.

The popup overlay bug was a namespace-scope vector of shared_ptr<UIElement>.
It looked like an implementation detail of close(), but its lifetime was the
process: one window's open() advanced another window's retirement generation,
tests inherited objects from earlier tests, and the 64-entry cap could release
an object a callback stack was still using.

This rule judges the shape, not every global:

  * a mutable namespace-scope smart pointer, or any declaration containing one
    (std::shared_ptr / std::unique_ptr, a container of them, a type-deduced
    `auto x = std::make_shared<...>()`, and project aliases such as
    UIElementRef);
  * a function-local static of the same shape.

Const / constexpr / consteval / constinit values are values, not mutable state.
thread_local is thread lifetime, not process lifetime. Class members are not
judged here: the header checks already cover per-image inline statics, and an
out-of-line definition still lands at namespace scope and is judged.

A declaration that must stay process-global says why, on the same line or the
line above:

    // global-owner-waiver: <a reason that could be shown wrong>
    std::unordered_map<int, std::unique_ptr<Entry>> g_registry;

Usage:
    uv run --python 3.12 python -m ya_tools.checks.check_global_owners
    uv run --python 3.12 python -m ya_tools.checks.check_global_owners --strict
    uv run --python 3.12 python -m ya_tools.checks.check_global_owners --self-test
"""

from __future__ import annotations

import argparse
import re
import sys
from dataclasses import dataclass
from pathlib import Path

from ya_tools.paths import REPO_ROOT

DEFAULT_ROOTS = [REPO_ROOT / "Engine" / "Source"]

SKIP_DIR_NAMES = {"Generated", "ThirdParty", "build", "__pycache__"}
SOURCE_SUFFIXES = {".cpp", ".cc", ".mm", ".h"}

WAIVER = re.compile(r"global-owner-waiver:\s*(?P<reason>\S.*)$", re.IGNORECASE)
NOT_MUTABLE_STATE = {"const", "constexpr", "consteval", "constinit", "thread_local"}
COMMENT_OR_STRING = re.compile(
    r"//[^\n]*|/\*.*?\*/|\"(?:\\.|[^\"\\])*\"|'(?:\\.|[^'\\])*'", re.DOTALL)

ALIAS = re.compile(
    r"\busing\s+(?P<name>[A-Za-z_]\w*)\s*=\s*(?:std::)?(?:shared_ptr|unique_ptr)\s*<")
TYPEDEF = re.compile(
    r"\btypedef\s+(?:std::)?(?:shared_ptr|unique_ptr)\s*<[^;]+>\s+(?P<name>[A-Za-z_]\w*)\s*;")

NAMESPACE_OPEN = re.compile(r"\bnamespace\b")
TYPE_OPEN = re.compile(r"\b(?:class|struct|union|enum)\b")
FUNCTION_OPEN = re.compile(r"\)\s*(?:const|noexcept|override|final|->[^{]*)?\{|\)\s*\{")
FUNCTION_TAIL = re.compile(
    r"\)\s*(?:const|volatile|noexcept(?:\s*\([^)]*\))?|override|final|->\s*[^;{]+)?$")


@dataclass(frozen=True)
class Finding:
    path: Path
    line: int
    scope: str
    text: str
    waiver: str | None = None


def strip_comments_and_strings(source: str) -> str:
    """Blank comments and literals but keep newlines so line numbers survive."""

    def blank(match: re.Match[str]) -> str:
        return "".join(ch if ch == "\n" else " " for ch in match.group(0))

    return COMMENT_OR_STRING.sub(blank, source)


def blank_preprocessor(source: str) -> str:
    """Blank directives and continuation lines: a macro body is not a declaration in this TU."""
    out: list[str] = []
    continuation = False
    for line in source.splitlines(keepends=True):
        directive = continuation or line.lstrip().startswith("#")
        if directive:
            out.append("".join(ch if ch == "\n" else " " for ch in line))
        else:
            out.append(line)
        continuation = directive and line.rstrip("\n").rstrip().endswith("\\")
    return "".join(out)


def strip_templates(text: str) -> str:
    """Remove balanced <...> so a const inside a template argument is not read as the object's."""
    out: list[str] = []
    depth = 0
    for ch in text:
        if ch == "<":
            depth += 1
        elif ch == ">":
            depth = max(0, depth - 1)
        elif depth == 0:
            out.append(ch)
    return "".join(out)


def scope_kind(pending: str) -> str:
    tail = " ".join(pending.split())[-200:]
    if NAMESPACE_OPEN.search(tail):
        return "namespace"
    if TYPE_OPEN.search(tail):
        return "type"
    if FUNCTION_OPEN.search(tail) or FUNCTION_TAIL.search(tail):
        return "function"
    return "block"


def waiver_at(lines: list[str], line_index: int) -> str | None:
    for probe in (line_index, line_index - 1):
        if 0 <= probe < len(lines):
            found = WAIVER.search(lines[probe])
            if found:
                return found.group("reason").strip()
    return None


def owning_pattern(aliases: set[str]) -> re.Pattern[str]:
    names = sorted({"shared_ptr", "unique_ptr", "stdptr", "make_shared", "make_unique", *aliases})
    return re.compile(r"\b(?:" + "|".join(re.escape(name) for name in names) + r")\b")


def line_of(code: str, offset: int) -> int:
    return code.count("\n", 0, offset) + 1


def scan_text(path: Path, raw: str, aliases: set[str]) -> list[Finding]:
    code = strip_comments_and_strings(blank_preprocessor(raw))
    lines = raw.splitlines()
    owning = owning_pattern(aliases)

    findings: list[Finding] = []
    stack: list[str] = []
    pending: list[str] = []
    statement_start = 0
    paren_depth = 0
    initializer_braces = 0

    def judge(statement: str, start: int) -> None:
        text = statement.strip()
        if not text or text.startswith("#"):
            return
        if re.match(r"(?:using|typedef|static_assert|template)\b", text):
            return
        if not owning.search(text):
            return
        head = re.split(r"[={]", text, maxsplit=1)[0]
        head = strip_templates(head)
        words = set(re.findall(r"[A-Za-z_]\w*", head))
        if words & NOT_MUTABLE_STATE:
            return
        if "(" in head:
            return

        scope = stack[-1] if stack else "namespace"
        if scope == "type":
            return
        if scope != "namespace" and "static" not in words:
            return

        leading = len(statement) - len(statement.lstrip())
        line_index = line_of(code, start + leading)
        findings.append(Finding(
            path=path,
            line=line_index,
            scope=scope,
            text=" ".join(text.split())[:160],
            waiver=waiver_at(lines, line_index - 1),
        ))

    i = 0
    length = len(code)
    while i < length:
        ch = code[i]
        if ch == "(":
            paren_depth += 1
            pending.append(ch)
        elif ch == ")":
            paren_depth = max(0, paren_depth - 1)
            pending.append(ch)
        elif ch == "{":
            if initializer_braces > 0:
                initializer_braces += 1
                pending.append(ch)
            elif scope_kind("".join(pending)) == "block" and owning.search("".join(pending)):
                initializer_braces = 1
                pending.append(ch)
            else:
                stack.append(scope_kind("".join(pending)))
                pending.clear()
                statement_start = i + 1
        elif ch == "}":
            if initializer_braces > 0:
                initializer_braces -= 1
                pending.append(ch)
            else:
                if stack:
                    stack.pop()
                pending.clear()
                statement_start = i + 1
        elif ch == ";" and paren_depth == 0:
            judge(code[statement_start:i + 1], statement_start)
            pending.clear()
            statement_start = i + 1
        else:
            pending.append(ch)
        i += 1
    return findings


def source_files(roots: list[Path]) -> list[Path]:
    files: list[Path] = []
    for root in roots:
        if not root.exists():
            continue
        for path in root.rglob("*"):
            if path.suffix not in SOURCE_SUFFIXES or not path.is_file():
                continue
            if any(part in SKIP_DIR_NAMES for part in path.parts):
                continue
            files.append(path)
    return sorted(files)


def alias_names(files: list[Path]) -> set[str]:
    names: set[str] = set()
    for path in files:
        raw = path.read_text(encoding="utf-8", errors="replace")
        code = strip_comments_and_strings(raw)
        names.update(match.group("name") for match in ALIAS.finditer(code))
        names.update(match.group("name") for match in TYPEDEF.finditer(code))
    return names


def selftest() -> int:
    cases = [
        ("namespace-vector", "std::vector<std::shared_ptr<Foo>> g_items;\n", 1),
        ("namespace-map", "std::unordered_map<int, std::unique_ptr<Foo>> g_items;\n", 1),
        ("namespace-braced-init", "std::vector<std::shared_ptr<Foo>> g_items{make(), make()};\n", 1),
        ("auto-make-shared", "auto g_item = std::make_shared<Foo>();\n", 1),
        ("local-static", "void f()\n{\n    static std::vector<std::shared_ptr<Foo>> s_items;\n}\n", 1),
        ("local-static-const-member", "void f() const\n{\n    static std::vector<std::shared_ptr<Foo>> s_items;\n}\n", 1),
        ("weak", "std::vector<std::weak_ptr<Foo>> g_items;\n", 0),
        ("const", "const std::vector<std::shared_ptr<Foo>> g_items;\n", 0),
        ("const-template-argument", "std::vector<std::shared_ptr<const Foo>> g_items;\n", 1),
        ("constinit", "constinit std::vector<std::shared_ptr<Foo>> g_items;\n", 0),
        ("thread-local", "thread_local std::vector<std::shared_ptr<Foo>> g_items;\n", 0),
        ("class-member", "struct Holder\n{\n    static std::vector<std::shared_ptr<Foo>> items;\n};\n", 0),
        ("local", "void f()\n{\n    std::vector<std::shared_ptr<Foo>> items;\n}\n", 0),
        ("function-return", "std::shared_ptr<Foo> make();\n", 0),
        ("alias-declaration", "using FooRef = std::shared_ptr<Foo>;\n", 0),
        ("alias-use", "std::vector<UIElementRef> g_items;\n", 1),
        ("macro-body", "#define MAKE_ONE(Class)                       \\\n"
                       "    std::unique_ptr<Register<Class>> reg = nullptr; \\\n"
                       "    reg = std::make_unique<Register<Class>>();\n", 0),
        ("waived", "// global-owner-waiver: the registry is the process-wide authority\n"
                   "std::vector<std::shared_ptr<Foo>> g_items;\n", 0),
        ("waiver-needs-reason", "// global-owner-waiver:\n"
                                "std::vector<std::shared_ptr<Foo>> g_items;\n", 1),
    ]
    failed = False
    checked = 0
    aliases = {"UIElementRef"}
    for label, text, expected in cases:
        findings = scan_text(Path("selftest/" + label + ".cpp"), text, aliases)
        reported = [finding for finding in findings if not finding.waiver]
        checked += 1
        if len(reported) != expected:
            failed = True
            print(f"FAIL {label}: expected {expected} unwaived finding(s), got {len(reported)}")
            for finding in findings:
                print(f"       {finding.scope} waiver={finding.waiver!r} {finding.text}")
    print(f"self-test: {checked} cases, " + ("passed" if not failed else "FAILED"))
    return 1 if failed else 0


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--paths", nargs="*", type=Path, default=None,
                        help="roots to scan (default: Engine/Source)")
    parser.add_argument("--strict", action="store_true",
                        help="exit 1 when an unwaived declaration is found")
    parser.add_argument("--self-test", action="store_true",
                        help="judge fixtures instead of the tree")
    args = parser.parse_args(argv)

    if args.self_test:
        return selftest()

    roots = ([p if p.is_absolute() else (REPO_ROOT / p) for p in args.paths]
             if args.paths else DEFAULT_ROOTS)
    files = source_files(roots)
    if not files:
        print("FAIL no source files under " + ", ".join(str(root) for root in roots)
              + ": refusing to report green")
        return 2

    aliases = alias_names(files)
    findings: list[Finding] = []
    for path in files:
        findings += scan_text(path, path.read_text(encoding="utf-8", errors="replace"), aliases)

    waived = [finding for finding in findings if finding.waiver]
    open_findings = [finding for finding in findings if not finding.waiver]

    print(f"source files scanned: {len(files)}")
    print(f"global-owner findings: {len(findings)} ({len(open_findings)} unwaived, {len(waived)} waived)")
    if waived:
        print("\nprocess-wide on purpose:")
        for finding in waived:
            print(f"  {finding.path.relative_to(REPO_ROOT)}:{finding.line}  {finding.waiver}")
    if open_findings:
        print("\nthe owner needs a per-tree / caller-held lifetime, or a stated reason:")
        for finding in sorted(open_findings, key=lambda f: (str(f.path), f.line)):
            print(f"  {finding.path.relative_to(REPO_ROOT)}:{finding.line}"
                  f"  [{finding.scope}] {finding.text}")
    if args.strict and open_findings:
        print(f"\nFAIL: {len(open_findings)} process-global owning declaration(s) without a waiver",
              file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
