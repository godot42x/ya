#!/usr/bin/env python3
"""A destructor may log -- unless its object has static storage duration.

The hazard is not "logging in a destructor" as such: a local widget or a heap image can log on its
way out all it likes. The hazard is a destructor that runs from `__cxa_finalize`, after the logger's
own statics may be gone: writing that line locks a dead mutex and turns a process with every test
passing into SIGABRT. Both bugs this rule came from were exactly that shape -- `~AssetManager` on a
function-local static, `~TaskQueue` on the same pattern -- not destructors in general.

So the check finds logging destructors first, then asks whether the same class is ever held in
static storage anywhere in Engine/Source:

  - `static Foo x;`, `static Foo& x = ...`, `static const Foo x;` inside a function or namespace
  - `static std::unique_ptr<Foo>` / `shared_ptr<Foo>` (destroyed at exit, so the destructor runs)
  - a file-scope `Foo gThing;`

A pointer static (`static Foo* p = new Foo();`) is not counted: that object is never destroyed, so
its destructor never runs at exit. Classes that only live on the stack or the heap are fine.

False positives are possible when two namespaces use the same class name; the message names the
static site so the reader can judge. That is the cheap direction: a missed static destructor is a
silent SIGABRT, an extra message is a minute of reading.

Usage: uv run --python 3.12 python -m ya_tools.checks.check_destructor_logging [--self-test]
"""

from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

from ya_tools.paths import REPO_ROOT

REPO = REPO_ROOT
SOURCE_ROOT = REPO / "Engine" / "Source"
SUFFIXES = (".cpp", ".h", ".mm")

LOG_TOKENS = re.compile(r"\b(YA_CORE_(?:TRACE|DEBUG|INFO|WARN|ERROR|ASSERT)|YA_PROFILE_FUNCTION_LOG)\b")
DESTRUCTOR = re.compile(r"(?<![A-Za-z0-9_])~([A-Za-z_]\w*)\s*\(")


def find_body(text: str, open_brace: int) -> int | None:
    depth = 0
    for index in range(open_brace, len(text)):
        char = text[index]
        if char == "{":
            depth += 1
        elif char == "}":
            depth -= 1
            if depth == 0:
                return index + 1
    return None


def logging_destructors(text: str) -> list[tuple[str, int, str]]:
    """(class name, line, token) for every destructor body that logs."""
    found: list[tuple[str, int, str]] = []
    for match in DESTRUCTOR.finditer(text):
        depth = 1
        index = match.end()
        while index < len(text) and depth > 0:
            if text[index] == "(":
                depth += 1
            elif text[index] == ")":
                depth -= 1
            index += 1
        brace = text.find("{", index)
        semicolon = text.find(";", index)
        if brace < 0 or (0 <= semicolon < brace):
            continue
        end = find_body(text, brace)
        if end is None:
            continue
        log = LOG_TOKENS.search(text[brace:end])
        if log is None:
            continue
        found.append((match.group(1), text.count("\n", 0, match.start()) + 1, log.group(1)))
    return found


def static_instance_of(name: str, text: str) -> tuple[int, str] | None:
    """First static-storage object of `name` in this text, as (line, snippet)."""
    patterns = (
        re.compile(rf"\bstatic\s+(?:const\s+)?(?:struct\s+|class\s+)?{name}\s*&?\s+[A-Za-z_]\w*\s*[;{{=]"),
        # `shared_ptr<Name> create(...)` is a static member function, not a static object: the name
        # must be followed by `;`, `{` or `=`, never by `(`.
        re.compile(rf"\bstatic\s+std::(?:unique_ptr|shared_ptr)\s*<\s*{name}\s*>\s+[A-Za-z_]\w*\s*(?=[;{{=])"),
        re.compile(rf"^(?:const\s+)?{name}\s+[A-Za-z_]\w*\s*[;{{]", re.MULTILINE),
    )
    for pattern in patterns:
        match = pattern.search(text)
        if match is None:
            continue
        snippet = match.group(0)
        if "*" in snippet:
            continue
        line = text.count("\n", 0, match.start()) + 1
        return line, snippet.strip()
    return None


def scan_corpus(files: dict[str, str]) -> list[str]:
    candidates: list[tuple[str, str, int, str]] = []
    for label, text in files.items():
        for name, line, token in logging_destructors(text):
            candidates.append((label, name, line, token))

    findings: list[str] = []
    for label, name, line, token in candidates:
        for other_label, text in files.items():
            site = static_instance_of(name, text)
            if site is None:
                continue
            site_line, snippet = site
            findings.append(
                f"{label}:{line}: destructor {name} logs ({token}) and {name} has static storage at "
                f"{other_label}:{site_line} (`{snippet}`) -- it is destroyed at exit, after the logger may "
                f"be gone; shut it down explicitly or do not log there",
            )
            break
    return findings


def scan_repository() -> list[str]:
    files: dict[str, str] = {}
    for path in sorted(SOURCE_ROOT.rglob("*")):
        if path.suffix not in SUFFIXES or not path.is_file():
            continue
        try:
            files[str(path.relative_to(REPO))] = path.read_text(encoding="utf-8", errors="ignore")
        except OSError:
            continue
    return scan_corpus(files)


def self_test() -> int:
    def logging_dtor(name: str = "Foo") -> str:
        return f'{name}::~{name}() {{ YA_CORE_INFO("bye"); }}\n'

    cases = [
        ("function-local static", {
            "a.cpp": logging_dtor() + "Foo& Foo::get() { static Foo instance; return instance; }\n",
        }, 1),
        ("namespace-scope object", {
            "a.cpp": logging_dtor() + "Foo gFoo;\n",
        }, 1),
        ("static unique_ptr", {
            "a.cpp": logging_dtor() + "static std::unique_ptr<Foo> gFoo = std::make_unique<Foo>();\n",
        }, 1),
        ("pointer static is never destroyed", {
            "a.cpp": logging_dtor() + "Foo& Foo::get() { static Foo* instance = new Foo(); return *instance; }\n",
        }, 0),
        ("stack and heap objects only", {
            "a.cpp": logging_dtor() + "void f() { Foo local; auto* heap = new Foo(); delete heap; }\n",
        }, 0),
        ("silent destructor on a static", {
            "a.cpp": "Foo::~Foo() { reset(); }\nstatic Foo gFoo;\n",
        }, 0),
        ("static factory returning shared_ptr is a function", {
            "a.cpp": logging_dtor() + "class Foo { public: static std::shared_ptr<Foo> create(); };\n",
        }, 0),
    ]
    failures = 0
    for label, files, expected in cases:
        found = len(scan_corpus(files))
        if found != expected:
            failures += 1
            print(f"FAIL self-test {label}: expected {expected} finding(s), got {found}")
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
        print(f"{len(findings)} static-lifetime destructor(s) log; report from the explicit shutdown path instead")
        return 1
    print("no logging destructor has a static-storage instance in Engine/Source")
    return 0


if __name__ == "__main__":
    sys.exit(main())
