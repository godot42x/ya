#!/usr/bin/env python3
"""A renderable image has one name in the engine source: ImageResource.

Contract RENDER-AUTH-02: image resources are ImageResource (identity, lifetime, handles), a render
target is only a declaration (RenderTargetSpec), and Texture is a sampling view. The parallel wrapper
RenderTexture -- a struct that forwarded every getter to the resource it also owned -- is deleted.
Keeping the name available is how it comes back: the next reader looking for "the texture of a render
target" finds an old mention, rebuilds the wrapper, and every reason the contract gives for the
deletion is silently undone.

What fails: any line under Engine/Source that contains the identifier fragment RenderTexture. The
exemption table is empty on purpose -- it is a named constant so that an exemption is a visible edit in
this file, never a quiet widening of the grep.

Every file is scanned, not only .cpp/.h: a stale mention in a comment, a .lua build file or an .md note
is exactly the kind of surviving reference that makes a deleted type look alive again.

--self-test builds a scratch tree with one clean file and one offending file and runs the same scan on
it. A checker that cannot go red would happily pass a tree that still names the wrapper, so the red
half is asserted here rather than remembered.

Run from anywhere. Exit code 1 when a mention remains.
"""

from __future__ import annotations

import sys
import tempfile
from pathlib import Path

from ya_tools.paths import REPO_ROOT  # the one path authority

REPO = REPO_ROOT
SOURCE_ROOT = Path("Engine/Source")
NEEDLE = "RenderTexture"

#: Repository-relative paths that may still name it. Empty on purpose: the contract has no exemptions.
EXEMPT: tuple[str, ...] = ()


def scan(root: Path) -> tuple[int, list[tuple[Path, int, str]]]:
    """Files scanned, and every (file, line number, line) under root that names the wrapper."""
    scanned = 0
    findings: list[tuple[Path, int, str]] = []
    for path in sorted(root.rglob("*")):
        if not path.is_file():
            continue
        scanned += 1
        if path.relative_to(root).as_posix() in EXEMPT:
            continue
        try:
            text = path.read_text(encoding="utf-8", errors="ignore")
        except OSError:
            continue
        for number, line in enumerate(text.splitlines(), 1):
            if NEEDLE in line:
                findings.append((path, number, line.strip()))
    return scanned, findings


def self_test() -> int:
    with tempfile.TemporaryDirectory() as scratch:
        root = Path(scratch) / SOURCE_ROOT
        (root / "deep").mkdir(parents=True)
        (root / "clean.h").write_text("struct ImageResource;\nstruct ImageResourceCreateInfo;\n")
        if scan(root)[1]:
            print("self-test: a tree that only names ImageResource was reported red")
            return 1

        (root / "deep" / "leak.cpp").write_text("// RenderTexture was deleted\nint x = 0;\n")
        _, findings = scan(root)
        if len(findings) != 1:
            print(f"self-test: expected exactly one finding, got {len(findings)}")
            return 1
        _, number, line = findings[0]
        if number != 1 or NEEDLE not in line:
            print(f"self-test: reported the wrong line {number}: {line!r}")
            return 1

    print("self-test: green tree passes, a surviving mention fails")
    return 0


def main() -> int:
    if "--self-test" in sys.argv[1:]:
        return self_test()

    root = REPO / SOURCE_ROOT
    scanned, findings = scan(root)
    for path, number, line in findings:
        print(f"{path.relative_to(REPO)}:{number}: {line}")
    if findings:
        print(f"\n{len(findings)} line(s) under {root} still name the deleted parallel wrapper"
              " (RENDER-AUTH-02): use ImageResource, and RenderTargetSpec for a target declaration")
        return 1
    print(f"render-resource-vocabulary: ok ({scanned} files under {root} name ImageResource only)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
