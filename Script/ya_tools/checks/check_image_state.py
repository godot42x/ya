#!/usr/bin/env python3
"""The engine's exported state has one authority per process, not one per image.

Why
---
A release build hides the executable's symbols (xmake's mode.release sets
symbols=hidden for every non-shared target) while the dylibs keep default
visibility. That makes one header produce two different things in two images:

  * a mutable inline static becomes a private copy in the binary and an exported
    symbol in the dylib, so writer and reader update different variables with the
    same name;
  * a class with no key function gets a private type_info per image on Darwin, so
    a catch (or a std::any_cast) across the boundary misses its own type.

Both were measured in the release build on 2026-11-29: the allocator counters
were "weak private external" in the test object and "weak external" in Core, and
"typeinfo for ya::script::ScriptError" was "weak private external" in both.

Rules
-----
Only public headers are judged (*/0_include/...): they are what another image
consumes, so a per-image copy written in one is written into the interface.

R1  no mutable "inline static" data member, and no mutable "inline static" at
    namespace scope. const/constexpr/consteval/constinit are values, not state;
    functions are not state.

R2  a type deriving from std::exception (directly or through another type in
    these headers) needs an out-of-line key function: a virtual member declared
    but not defined in the header (normally the destructor) whose definition is
    found in a source file of the same module. That is what leaves one type_info,
    in the module that owns the definition.

    An explicit visibility attribute is NOT accepted as the remedy. Measured on
    this toolchain: __attribute__((visibility("default"))) and
    type_visibility("default") both leave a keyless class's type_info "weak
    private external"; only the key function changes it.

identity-key  no std::type_index, and no typeid(...).hash_code() or typeid(...) comparison,
    in a public header: those are compared across images, and under mixed
    visibility neither the type_info nor its hash_code matches (measured:
    operator_eq=0, hash_eq=0). The stable key already exists -- refl::type_index_v<T>
    hashes the compiler type name at compile time (Core/TypeIndex.h re-exports it
    as ya::type_index_v) and is the same value in every image.

    typeid(T).name() is NOT judged: the mangled name is the same string in every
    image, so it is data a reader may print or key on. Only equality, hashing and
    std::type_index turn a type into an identity.

Waiver
------
A declaration that must stay per image says why, on the line above or the same
line:

    // image-state-waiver: <a reason that could be shown wrong>
    inline static Thing s_thing;

The reason is required. Review reads it as the falsifiable claim it is, which is
why "it is fine" is not one: Core/Profiling/StaticInitProfiler.h is the sample,
its markers have to be one per TU so the earliest static initialisation is the
one recorded.

Usage
-----
    uv run --python 3.12 python -m ya_tools.checks.check_image_state           # report
    uv run --python 3.12 python -m ya_tools.checks.check_image_state --strict  # exit 1 on findings
    uv run --python 3.12 python -m ya_tools.checks.check_image_state --self-test

    --changed [--base REV] judges only the public headers touched by
    "git diff --name-only REV -- '*.h'", for a commit hook. The default run still judges
    every public header, and both paths go through the same rule functions.
"""

from __future__ import annotations

import argparse
import re
import sys
import tempfile
from dataclasses import dataclass, replace
from pathlib import Path

from ya_tools import launch
from ya_tools.paths import REPO_ROOT

DEFAULT_ROOTS = [REPO_ROOT / "Engine" / "Source"]

SKIP_DIR_NAMES = {"Generated", "ThirdParty", "build", "__pycache__"}
SOURCE_SUFFIXES = {".cpp", ".cc", ".mm"}

WAIVER = re.compile(r"image-state-waiver:\s*(?P<reason>\S.*)$", re.IGNORECASE)
INLINE_STATIC = re.compile(r"\b(?:inline\s+static|static\s+inline)\b")
NOT_STATE = re.compile(r"\b(?:constexpr|consteval|constinit|const)\b")
COMMENT_OR_STRING = re.compile(
    r"//[^\n]*|/\*.*?\*/|\"(?:\\.|[^\"\\])*\"|'(?:\\.|[^'\\])*'", re.DOTALL)
#: The standard base classes that make a type catchable, and so need one type_info.
EXCEPTION_BASE = re.compile(
    r"\bstd::(?:exception|runtime_error|logic_error|bad_alloc|bad_cast|bad_any_cast|"
    r"bad_typeid|bad_function_call|\w+_error)\b")
#: R3. The argument of typeid may itself carry one level of parentheses.
TYPEID_CALL = r"\btypeid\s*\([^()]*(?:\([^()]*\)[^()]*)*\)"
TYPE_IDENTITY = [
    (re.compile(r"\bstd::type_index\b"), "std::type_index"),
    (re.compile(TYPEID_CALL + r"\s*\.\s*hash_code\b"), "typeid(...).hash_code()"),
    (re.compile(TYPEID_CALL + r"\s*(?:==|!=)"), "typeid(...) comparison"),
]
TYPE_DEFINITION = re.compile(r"\b(?:class|struct)\s+(?P<name>[A-Za-z_]\w*)\s*(?::(?P<bases>[^{]*))?\{")


@dataclass(frozen=True)
class Finding:
    path: Path
    line: int
    rule: str
    text: str
    waiver: str | None = None


def strip_comments_and_strings(source: str) -> str:
    """Blank comments and literals but keep newlines so line numbers survive."""

    def blank(match: re.Match[str]) -> str:
        return "".join(ch if ch == "\n" else " " for ch in match.group(0))

    return COMMENT_OR_STRING.sub(blank, source)


def public_headers(roots: list[Path]) -> list[Path]:
    headers: list[Path] = []
    for root in roots:
        if not root.exists():
            continue
        for path in root.rglob("*.h"):
            if any(part in SKIP_DIR_NAMES for part in path.parts):
                continue
            if "0_include" in path.parts:
                headers.append(path)
    return sorted(headers)


def changed_public_headers(base: str) -> list[Path] | None:
    """Public headers touched by the diff against base, or None when git cannot answer."""
    command = ["git", "-C", str(REPO_ROOT), "diff", "--name-only", base, "--", "*.h"]
    try:
        completed = launch.run(command, capture_output=True, text=True, check=True)
    except (OSError, subprocess.CalledProcessError):
        return None
    headers: list[Path] = []
    for line in completed.stdout.splitlines():
        path = REPO_ROOT / line.strip()
        if path.suffix == ".h" and "0_include" in path.parts and path.is_file():
            headers.append(path)
    return sorted(headers)


def module_root(header: Path) -> Path:
    """The directory the header's module owns: everything before its 0_include."""
    parts = header.parts
    index = len(parts) - 1 - parts[::-1].index("0_include")
    return Path(*parts[:index])


def waiver_at(lines: list[str], line_index: int) -> str | None:
    for probe in (line_index, line_index - 1):
        if 0 <= probe < len(lines):
            found = WAIVER.search(lines[probe])
            if found:
                return found.group("reason").strip()
    return None


def inline_statics(header: Path, code: str, lines: list[str]) -> list[Finding]:
    """R1: a mutable inline static in a public header is a per-image copy."""
    findings: list[Finding] = []
    for match in INLINE_STATIC.finditer(code):
        end = code.find(";", match.end())
        if end == -1:
            continue
        statement = code[match.start():end]
        line_index = code.count("\n", 0, match.start())
        # A declaration on a macro-continuation line is per expansion by construction: there is no
        # single variable to move it to, and no line to put a waiver on.
        if line_index < len(lines) and lines[line_index].rstrip().endswith("\\"):
            continue
        # The declarator starts after the specifiers: everything before the first = or { is type and
        # storage. A ( there means a function, which is not state.
        head = re.split(r"[={]", statement, maxsplit=1)[0]
        if "(" in head:
            continue
        if NOT_STATE.search(head):
            continue
        finding = Finding(path=header, line=line_index + 1, rule="inline-static",
                          text=" ".join(statement.split())[:140])
        findings.append(replace(finding, waiver=waiver_at(lines, line_index)))
    return findings


def source_defines(name: str, module: Path) -> bool:
    """True when a source file of this module defines a key function of name."""
    if not module.exists():
        return False
    # The key function is normally the destructor, so the qualifier may carry a ~.
    definition = re.compile(r"\b" + re.escape(name) + r"\s*::\s*[*&]?\s*~?\s*" + re.escape(name) + r"\s*\(")
    for path in module.rglob("*"):
        if not path.is_file() or path.suffix not in SOURCE_SUFFIXES:
            continue
        if any(part in SKIP_DIR_NAMES for part in path.parts):
            continue
        try:
            text = strip_comments_and_strings(path.read_text(encoding="utf-8", errors="replace"))
        except OSError:
            continue
        if definition.search(text):
            return True
    return False


def declared_key_function(name: str, body: str) -> bool:
    """A destructor, or another virtual member, declared and left for a .cpp."""
    if re.search(r"~\s*" + re.escape(name) + r"\s*\(\s*\)\s*;", body):
        return True
    # virtual void f(); -- a declaration with no body. A definition in the header ends with {.
    for match in re.finditer(r"virtual\b[^;{}]*;", body):
        declaration = match.group(0)
        if "~" in declaration or "(" in declaration:
            return True
    return False


def type_findings(header: Path, code: str, lines: list[str],
                  known_exceptions: set[str]) -> list[Finding]:
    """R2: an exception type needs one type_info, so an out-of-line key function."""
    findings: list[Finding] = []
    module = module_root(header)
    for match in TYPE_DEFINITION.finditer(code):
        name = match.group("name")
        bases = match.group("bases") or ""
        is_exception = bool(EXCEPTION_BASE.search(bases)) or any(
            re.search(r"\b" + re.escape(known) + r"\b", bases) for known in known_exceptions)
        if not is_exception:
            continue
        line_index = code.count("\n", 0, match.start())
        body_start = match.end() - 1
        body_end = code.find("};", body_start)
        body = code[body_start: body_end if body_end != -1 else len(code)]
        declared = declared_key_function(name, body)
        if declared and source_defines(name, module):
            continue
        why = "no key function" if not declared else "key function declared but not defined in this module"
        finding = Finding(path=header, line=line_index + 1, rule="exception-typeinfo",
                          text=" ".join((name + " : " + bases.strip() + " (" + why + ")").split()))
        findings.append(replace(finding, waiver=waiver_at(lines, line_index)))
    return findings


def type_identity_findings(header: Path, code: str, lines: list[str]) -> list[Finding]:
    """R3: std::type_index and typeid identity do not survive the image boundary."""
    findings: list[Finding] = []
    reported: set[int] = set()
    for pattern, label in TYPE_IDENTITY:
        for match in pattern.finditer(code):
            line_index = code.count("\n", 0, match.start())
            if line_index in reported:
                continue
            reported.add(line_index)
            text = (" ".join(lines[line_index].split())[:120]
                    if line_index < len(lines) else match.group(0))
            finding = Finding(path=header, line=line_index + 1, rule="identity-key",
                              text=label + ": " + text)
            findings.append(replace(finding, waiver=waiver_at(lines, line_index)))
    return findings


def scan_headers(headers: list[Path]) -> list[Finding]:
    """Two passes: the direct std::exception types first, then their descendants."""
    parsed: list[tuple[Path, str, list[str]]] = []
    known: set[str] = set()
    for header in headers:
        raw = header.read_text(encoding="utf-8", errors="replace")
        code = strip_comments_and_strings(raw)
        parsed.append((header, code, raw.splitlines()))
        for match in TYPE_DEFINITION.finditer(code):
            if EXCEPTION_BASE.search(match.group("bases") or ""):
                known.add(match.group("name"))
    # Another pass so a type deriving from an engine exception is judged too. Deeper chains are
    # caught as the set grows; the loop stops when no name is added.
    for _ in range(len(known) + 1):
        added = False
        for _header, code, _lines in parsed:
            for match in TYPE_DEFINITION.finditer(code):
                name = match.group("name")
                bases = match.group("bases") or ""
                if name in known:
                    continue
                if any(re.search(r"\b" + re.escape(other) + r"\b", bases) for other in known):
                    known.add(name)
                    added = True
        if not added:
            break

    findings: list[Finding] = []
    for header, code, lines in parsed:
        findings.extend(inline_statics(header, code, lines))
        findings.extend(type_findings(header, code, lines, known))
        findings.extend(type_identity_findings(header, code, lines))
    return findings


def selftest() -> int:
    """Known-bad must go red, known-good must stay green, and each rule must fire.

    Every bad fixture is paired with the same text made good, so a scanner that silently matches
    nothing fails here instead of passing the tree.
    """
    cases = [
        ("member", "struct Holder\n{\n    inline static int s_count = 0;\n};\n", 1),
        ("namespace", "inline static int g_counter = 0;\n", 1),
        ("static-inline-order", "static inline int g_other = 0;\n", 1),
        ("constexpr", "struct Holder\n{\n    inline static constexpr int kCount = 3;\n};\n", 0),
        ("const", "struct Holder\n{\n    inline static const char* const kName = \"x\";\n};\n", 0),
        ("function", "struct Holder\n{\n    inline static int count() { return 0; }\n};\n", 0),
        ("waived", "// image-state-waiver: the counter is a per-image cache by design\n"
                   "inline static int g_cached = 0;\n", 0),
        ("waiver-needs-reason", "// image-state-waiver:\ninline static int g_blank = 0;\n", 1),
    ]
    failed = False
    checked = 0
    for label, text, expected in cases:
        findings = inline_statics(Path("selftest/" + label + ".h"), strip_comments_and_strings(text),
                                  text.splitlines())
        # What has to be reported is what is not waived: the waiver fixture is a finding the reason
        # has already answered.
        reported = [finding for finding in findings if not finding.waiver]
        checked += 1
        if len(reported) != expected:
            failed = True
            print(f"FAIL {label}: expected {expected} reported finding(s), got {len(reported)}")
            for finding in findings:
                print(f"       {finding.rule} waiver={finding.waiver!r} {finding.text}")

    identity_cases = [
        ("type-index", "struct Holder\n{\n    std::type_index type;\n};\n", 1),
        ("hash-code", "auto key = typeid(T).hash_code();\n", 1),
        ("compare", "bool same = typeid(T) == typeid(other);\n", 1),
        ("type-name", "const char* name = typeid(T).name();\n", 0),
        ("stable-key", "auto key = ya::type_index_v<T>;\n", 0),
        ("waived", "// image-state-waiver: the diagnostic map never leaves this image\n"
                    "std::type_index g_key;\n", 0),
    ]
    for label, text, expected in identity_cases:
        findings = type_identity_findings(Path("selftest/" + label + ".h"),
                                          strip_comments_and_strings(text), text.splitlines())
        reported = [finding for finding in findings if not finding.waiver]
        checked += 1
        if len(reported) != expected:
            failed = True
            print(f"FAIL {label}: expected {expected} reported finding(s), got {len(reported)}")
            for finding in findings:
                print(f"       {finding.rule} waiver={finding.waiver!r} {finding.text}")

    # R2 needs a module with a source file beside it, so the fixture tree lives in a temp dir. The
    # live tree is not used here: the point is the scanner, not today's source.
    with tempfile.TemporaryDirectory() as tmp:
        module = Path(tmp) / "Ep"
        public = module / "0_include" / "Ep"
        public.mkdir(parents=True)
        (public / "Keyed.h").write_text(
            "#pragma once\n#include <stdexcept>\n"
            "struct Keyed : std::runtime_error\n{\n    using std::runtime_error::runtime_error;\n"
            "    ~Keyed();\n};\n", encoding="utf-8")
        (module / "Ep.cpp").write_text("Keyed::~Keyed() = default;\n", encoding="utf-8")
        (public / "Keyless.h").write_text(
            "#pragma once\n#include <stdexcept>\n"
            "struct Keyless : std::runtime_error\n{\n    using std::runtime_error::runtime_error;\n};\n",
            encoding="utf-8")
        (public / "DeclaredNotDefined.h").write_text(
            "#pragma once\n#include <stdexcept>\n"
            "struct DeclaredNotDefined : std::runtime_error\n{\n"
            "    using std::runtime_error::runtime_error;\n    ~DeclaredNotDefined();\n};\n",
            encoding="utf-8")
        (public / "Identity.h").write_text(
            "#pragma once\n#include <typeindex>\n"
            "struct Identity\n{\n    std::type_index type;\n};\n",
            encoding="utf-8")
        (public / "Derived.h").write_text(
            "#pragma once\n#include \"Ep/Keyed.h\"\n"
            "struct Derived : Keyed\n{\n    using Keyed::Keyed;\n};\n", encoding="utf-8")

        paths = [public / name for name in
                 ("Derived.h", "Identity.h", "Keyed.h", "Keyless.h", "DeclaredNotDefined.h")]
        findings = scan_headers(paths)
        by_rule: dict[str, int] = {}
        for finding in findings:
            by_rule[finding.rule] = by_rule.get(finding.rule, 0) + 1
        checked += 1
        expected_rules = {"exception-typeinfo": 3, "identity-key": 1}
        if by_rule != expected_rules:
            failed = True
            print(f"FAIL fixture tree: expected {expected_rules}, got {by_rule}")
            for finding in findings:
                print(f"       {finding.path.name}:{finding.line} {finding.rule} {finding.text}")
        if not any(f.rule == "exception-typeinfo" and "Keyless" in f.text for f in findings):
            failed = True
            print("FAIL fixture tree: the keyless exception was not reported")
        if any(f.path.name == "Keyed.h" for f in findings):
            failed = True
            print("FAIL fixture tree: a keyed exception was reported")
        derived = [f for f in findings if f.path.name == "Derived.h"]
        if len(derived) != 1:
            failed = True
            print("FAIL fixture tree: a type deriving from an engine exception must be judged,"
                  f" got {len(derived)}")
        if not any(f.rule == "exception-typeinfo" and "not defined" in f.text for f in findings):
            failed = True
            print("FAIL fixture tree: a key function declared but never defined was not reported")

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
    parser.add_argument("--changed", action="store_true",
                        help="judge only the public headers touched by git diff against --base")
    parser.add_argument("--base", default="HEAD",
                        help="revision --changed diffs against (default: HEAD)")
    args = parser.parse_args(argv)

    if args.self_test:
        return selftest()

    roots = ([p if p.is_absolute() else (REPO_ROOT / p) for p in args.paths]
             if args.paths else DEFAULT_ROOTS)
    if args.changed:
        changed = changed_public_headers(args.base)
        if changed is None:
            print("FAIL --changed could not read git diff against " + args.base +
                  ": refusing to report green")
            return 2
        headers = changed
        print(f"changed mode: {len(headers)} public header(s) touched since {args.base}")
        if not headers:
            print("image-state: no public header changed, nothing to judge")
            return 0
    else:
        headers = public_headers(roots)
    if not headers:
        print("FAIL no public headers under " + ", ".join(str(root) for root in roots) +
              ": refusing to report green")
        return 2
    findings = scan_headers(headers)
    waived = [finding for finding in findings if finding.waiver]
    open_findings = [finding for finding in findings if not finding.waiver]

    print(f"public headers scanned: {len(headers)}")
    print(f"image-state findings: {len(findings)} ({len(open_findings)} unwaived, {len(waived)} waived)")
    for rule in ("inline-static", "exception-typeinfo", "identity-key"):
        print(f"  {rule:19s} {sum(1 for f in open_findings if f.rule == rule)}")
    if waived:
        print("\nper image on purpose:")
        for finding in waived:
            print(f"  {finding.path.relative_to(REPO_ROOT)}:{finding.line}  {finding.waiver}")
    if open_findings:
        print("\none definition would be the fix:")
        for finding in sorted(open_findings, key=lambda f: (str(f.path), f.line)):
            print(f"  {finding.path.relative_to(REPO_ROOT)}:{finding.line}"
                  f"  [{finding.rule}] {finding.text}")
    if args.strict and open_findings:
        print(f"\nFAIL: {len(open_findings)} image-state declaration(s) without a waiver",
              file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
