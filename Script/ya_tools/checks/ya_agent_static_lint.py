#!/usr/bin/env python3
"""Header static lint: one image, one variable -- or the reason it is not.

Why this exists
---------------
A function-local or in-class static that lives in a HEADER is instantiated once per
image that includes it. On macOS the engine links modules as dylibs with hidden
visibility, so the copies do not coalesce: writer and reader each get their own
variable with the same name. Two real defects came from exactly this:

  * the allocator's per-owner counters -- a module allocated megabytes and the
    report read zero, because stats() resolved into Core and the counters inlined
    into the caller;
  * the Render3D resource-prepare probe -- the processors incremented their copy,
    the test read its own, so "how many component views did this pass walk" was
    permanently 0.

Both looked like "the measurement is broken", not like "there are two of these".

What it checks
--------------
Only headers. Three shapes, each a separate copy of the variable:

  member      inline static data member, including inline static of a template.
              One per image (or per instantiation image) unless C++17 inline
              variable coalescing applies -- which hidden visibility defeats.
  function    static local inside a function defined in a header. One per image,
              because the function body is inlined/instantiated per image.
  namespace   static at namespace scope in a header: internal linkage, one per TU.

Anything constexpr/consteval is skipped: it is a compile-time value, not storage.

How to keep one on purpose
--------------------------
Sometimes a copy per image IS the point (a per-image registry, a cache keyed by
image). Say so on the declaration line or the line above:

    inline static int s_images = 0;  // YA_PER_IMAGE_STATIC: registry is per image by design

The marker is case-insensitive, needs a non-empty reason, and turns the hit from a
finding into a listed exception -- so the escape hatch documents itself in review.

Usage
-----
    uv run --python 3.12 python -m ya_tools.checks.ya_agent_static_lint            # report
    uv run --python 3.12 python -m ya_tools.checks.ya_agent_static_lint --strict   # exit 1 on findings
    uv run --python 3.12 python -m ya_tools.checks.ya_agent_static_lint --paths Engine/Source/Framework
"""

from __future__ import annotations

import argparse
import re
import sys
from dataclasses import dataclass
from pathlib import Path

from ya_tools.paths import REPO_ROOT  # the one path authority

DEFAULT_ROOTS = [REPO_ROOT / "Engine" / "Source"]

SKIP_DIR_NAMES = {"Generated", "ThirdParty", "build", "__pycache__"}

MARKER = re.compile(r"YA_PER_IMAGE_STATIC:\s*(?P<reason>\S.*)$", re.IGNORECASE)
STATIC = re.compile(r"\bstatic\b")
CONSTEXPR = re.compile(r"\b(constexpr|consteval|constinit)\b")
INLINE = re.compile(r"\binline\b")
SCOPE_OPEN = re.compile(r"\b(class|struct|union|enum|namespace)\b")
# A function body's opening brace is preceded by a parameter list; class/struct by a name.
FUNCISH = re.compile(r"\)\s*(const|noexcept|override|final|->[^{]*)?\{|\)\s*\{")
COMMENT_OR_STRING = re.compile(r"//[^\n]*|/\*.*?\*/|\"(?:\\.|[^\"\\])*\"|'(?:\\.|[^'\\])*'", re.DOTALL)


@dataclass(frozen=True)
class Finding:
    path: Path
    line: int
    shape: str
    text: str
    reason: str | None


def strip_comments_and_strings(source: str) -> str:
    """Blank out comments and literals but keep newlines so line numbers survive."""
    def blank(match: re.Match[str]) -> str:
        return "".join(ch if ch == "\n" else " " for ch in match.group(0))
    return COMMENT_OR_STRING.sub(blank, source)


def scope_kind(pending: str) -> str:
    """Classify the brace that is about to open, from the text in front of it."""
    # Collapse blanks first: comments are blanked out (not removed) so line numbers survive, and a long doc
    # comment before "class X" filled the whole look-back window with spaces -- the class then read as a
    # namespace and every data member inside it was reported with the wrong shape.
    tail = " ".join(pending.split())[-200:]
    if SCOPE_OPEN.search(tail):
        return "type"
    if FUNCISH.search(tail) or ("=" in tail and "{" in tail):
        return "function"
    if tail.endswith(")"):
        return "function"
    return "block"


def previous_line_marker(lines: list[str], index: int) -> str | None:
    for probe in (index, index - 1):
        if 0 <= probe < len(lines):
            found = MARKER.search(lines[probe])
            if found:
                return found.group("reason").strip()
    return None


def const_object(statement: str) -> bool:
    """True when the declaration is const before its initializer (an immutable per-image copy)."""
    declarator = statement.split("=")[0]
    words = declarator.replace("(", " ").replace(")", " ").replace("*", " ").split()
    return "const" in words


def scan_header(path: Path, immutable: list[tuple[Path, int, str]]) -> list[Finding]:
    raw = path.read_text(encoding="utf-8", errors="replace")
    lines = raw.splitlines()
    source = strip_comments_and_strings(raw)

    findings: list[Finding] = []
    stack: list[str] = []
    pending: list[str] = []
    line_of = lambda offset: source.count("\n", 0, offset) + 1  # noqa: E731

    i = 0
    length = len(source)
    while i < length:
        ch = source[i]
        if ch == "{":
            stack.append(scope_kind("".join(pending)[-400:]))
            pending.clear()
        elif ch == "}":
            if stack:
                stack.pop()
            pending.clear()
        elif ch == ";":
            pending.clear()
        else:
            pending.append(ch)

        if ch == "s" and STATIC.match(source, i):
            # Look at the statement this 'static' belongs to.
            line_no = line_of(i)
            statement_end = source.find(";", i)
            statement = source[i: statement_end if statement_end != -1 else min(i + 400, length)]
            if statement_end == -1 or "(" in statement.split("=")[0]:
                i += len("static")
                continue
            if CONSTEXPR.search(statement.split("=")[0]):
                i += len("static")
                continue
            # A const object copied per image cannot diverge: it is a value, not a second source of truth.
            # Counted and printed, but not a finding -- the fix "one definition" buys nothing for a constant.
            if const_object(statement):
                immutable.append((path, line_no, statement.strip()[:120]))
                i += len("static")
                continue
            # A declaration on a macro-continuation line is per expansion by construction: there is no single
            # variable to move it to, and a marker comment cannot live inside the continuation. Counted apart.
            if line_no - 1 < len(lines) and lines[line_no - 1].rstrip().endswith(chr(92)):
                immutable.append((path, line_no, statement.strip()[:120]))
                i += len("static")
                continue
            top = stack[-1] if stack else "namespace"
            # A class static data member with neither an initializer nor inline is a DECLARATION: its
            # definition -- the one variable -- lives in a .cpp. That is the fix, not a finding.
            if top == "type" and "=" not in statement and not INLINE.search(statement):
                i += len("static")
                continue
            if INLINE.search(statement) and top == "type":
                shape = "member"
            elif top in {"function", "block"}:
                shape = "function"
            else:
                shape = "namespace"
            findings.append(
                Finding(path=path, line=line_no, shape=shape, text=statement.strip()[:160],
                        reason=previous_line_marker(lines, line_no - 1))
            )
            i += len("static")
            continue
        i += 1
    return findings


def iter_headers(roots: list[Path]) -> list[Path]:
    headers: list[Path] = []
    for root in roots:
        if not root.exists():
            continue
        for path in root.rglob("*.h"):
            if any(part in SKIP_DIR_NAMES for part in path.parts):
                continue
            headers.append(path)
    return sorted(headers)


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--paths", nargs="*", type=Path, default=None, help="roots to scan (default: Engine/Source)")
    parser.add_argument("--strict", action="store_true", help="exit 1 when an unmarked static is found")
    parser.add_argument("--quiet", action="store_true", help="summary only")
    args = parser.parse_args(argv)

    roots = [p if p.is_absolute() else (REPO_ROOT / p) for p in args.paths] if args.paths else DEFAULT_ROOTS
    headers = iter_headers(roots)

    findings: list[Finding] = []
    immutable: list[tuple[Path, int, str]] = []
    for header in headers:
        findings.extend(scan_header(header, immutable))

    marked = [f for f in findings if f.reason]
    unmarked = [f for f in findings if not f.reason]
    by_shape: dict[str, int] = {}
    for finding in unmarked:
        by_shape[finding.shape] = by_shape.get(finding.shape, 0) + 1

    print(f"headers scanned: {len(headers)}")
    print(f"statics in headers: {len(findings)} ({len(unmarked)} unmarked, {len(marked)} declared per-image, "
          f"{len(immutable)} immutable copies not judged)")
    for shape in ("member", "function", "namespace"):
        if shape in by_shape:
            print(f"  {shape:9s} {by_shape[shape]}")

    if not args.quiet:
        if marked:
            print("\ndeclared per-image on purpose:")
            for finding in marked:
                print(f"  {finding.path.relative_to(REPO_ROOT)}:{finding.line}  {finding.reason}")
        if unmarked:
            print("\ncopy per image / per TU -- one variable would be the fix:")
            for finding in sorted(unmarked, key=lambda f: (str(f.path), f.line)):
                print(f"  {finding.path.relative_to(REPO_ROOT)}:{finding.line}  [{finding.shape}] {finding.text}")

    if args.strict and unmarked:
        print(f"\nFAIL: {len(unmarked)} header-static variable(s) without a reason", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
