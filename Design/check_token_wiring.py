#!/usr/bin/env python3
"""Fail when a design token has no read point.

Tokens reach the product in three ways, and a token is only real if one of them happens:

  1. a C++ read point           the fragment constant is used by a family or a control
                                (EditorTheme.h assigns it, Expander.cpp reads the style field, ...)
  2. a generator read point     the token is CONSUMED while generating the fragment
                                (text.color.tertiary is resolved into kDisclosureInk, so grepping
                                C++ for the token name finds nothing - by design)
  3. a family assignment        the shipped family carries the value (a subset of 1, but worth
                                naming: a constant that only appears in a comment is not wired)

This check covers 1 and 2. It exists because "configured but not wired" bit this project four
times - the uppercase header token, the unframed group strip, the 26pt header geometry that
resolved before attach, and a batch of 26 constants whose only consumer had been lost. Human review
missed all four; a grep does not.

Usage:
    python3 Design/check_token_wiring.py            # report and exit 1 on any dead constant
    python3 Design/check_token_wiring.py --list      # list every constant and where it is read
"""

from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

DESIGN = Path(__file__).resolve().parent
ROOT = DESIGN.parent
INC = ROOT / "Engine/Source/Framework/GUI/Tooling/0_include/GUI/Tooling/EditorThemeTokens.inc"
CPP_ROOTS = (ROOT / "Engine/Source",)
GENERATOR_ROOTS = (DESIGN,)

CONSTANT = re.compile(r"inline constexpr [\w:<>\s]+\s+(k[A-Za-z0-9_]+)\s*=")
# A constant that only ever appears inside its own fragment is not wiring: the .inc is the
# declaration, not the reader.
SELF = INC


def constant_names(text: str) -> list[str]:
    return CONSTANT.findall(text)


def sources(roots) -> list[Path]:
    files: list[Path] = []
    for root in roots:
        for pattern in ("*.h", "*.hpp", "*.cpp", "*.py", "*.inc"):
            files.extend(root.rglob(pattern))
    return [f for f in files if f.resolve() != SELF.resolve()]


def read_points(name: str, files: list[Path]) -> list[Path]:
    """Files that READ `name`.

    The generator that EMITS the constant is not a reader: its source necessarily contains the
    name inside a "inline constexpr ..." string. Counting that would make this check pass forever,
    which is exactly the failure mode it exists to prevent. So emission lines are skipped, and a
    generator only counts when it consumes the token some other way (resolving a token colour for
    another constant, feeding the sheet).
    """
    hits: list[Path] = []
    for path in files:
        try:
            text = path.read_text(encoding="utf-8", errors="replace")
        except OSError:
            continue
        declares_self = re.compile(r"inline constexpr[^=]*\b" + re.escape(name) + r"\b\s*=")
        mentions = re.compile(r"\b" + re.escape(name) + r"\b")
        for line in text.splitlines():
            if name not in line:
                continue
            # its OWN declaration is not a reader. An alias like
            # `inline constexpr float kRowHeight = kRowHeightBody;` IS a reader of kRowHeightBody,
            # so only a line that mentions the name once (the declaration) is skipped. A same-name
            # alias such as `kDebugPreviewHeight = editor_tokens::kDebugPreviewHeight` mentions it
            # twice and is a real read point.
            if declares_self.search(line) and len(mentions.findall(line)) == 1:
                continue
            if path.suffix == ".py" and ("lines.append" in line or '"inline constexpr' in line):
                continue  # the emitter, not a consumer
            hits.append(path)
            break
    return hits


def main() -> int:
    parser = argparse.ArgumentParser(description="Fail when a generated token has no read point.")
    parser.add_argument("--list", action="store_true", help="show every constant with its readers")
    args = parser.parse_args()

    if not INC.exists():
        print("missing fragment: " + str(INC), file=sys.stderr)
        return 1

    names = constant_names(INC.read_text(encoding="utf-8"))
    if not names:
        print("no constants found in " + str(INC), file=sys.stderr)
        return 1

    files = sources(CPP_ROOTS) + sources(GENERATOR_ROOTS)
    dead: list[str] = []
    for name in names:
        hits = read_points(name, files)
        if not hits:
            dead.append(name)
        elif args.list:
            print("%-24s %s" % (name, ", ".join(str(h.relative_to(ROOT)) for h in hits[:3])))

    if dead:
        print("", file=sys.stderr)
        print("dead tokens (generated, read by nothing): " + ", ".join(dead), file=sys.stderr)
        print("  a token without a read point is a comment that looks like configuration.", file=sys.stderr)
        print("  delete it from Design/tokens.json (it comes back with its reader), or wire it.",
              file=sys.stderr)
        return 1

    print("every generated token has a read point (%d constants)" % len(names))
    return 0


if __name__ == "__main__":
    sys.exit(main())
