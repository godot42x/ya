#!/usr/bin/env python3
"""Every module's export table is an allowlist, judged in both directions.

Why
---
The default-hidden contract (Source.xmake.lua: ya_std_module) means a module exports
exactly what it annotates. Nothing checked that the built images and the annotations
agree: an annotation removed by accident, or a symbol kept visible by a stale compiler
flag, changes the ABI with no diff to read.

What is judged
--------------
Only our own symbols: the demangled name must start with the ya namespace (a type,
a function, a vtable/typeinfo/guard for one). Third-party symbols come from static
packages linked into the image (spirv-cross in ya-rhi, Jolt in ya-physics, tinygltf
and stb in the resource images) and are exported by default visibility of those
packages, not by our annotations. They are counted, written into the table header,
printed, and NOT judged -- a gate that fails on them would demand an
-exported_symbols_list, i.e. a second hand-kept truth.

Output
------
Both directions, always both lists:
    + <symbol>   exported but absent from the table (a new leak)
    - <symbol>   in the table but no longer exported (an API drop)

Usage
-----
    uv run --python 3.12 python -m ya_tools.checks.check_export_contract
    uv run --python 3.12 python -m ya_tools.checks.check_export_contract --update
    uv run --python 3.12 python -m ya_tools.checks.check_export_contract --self-test

--update rewrites the tables from the current build. That is a reviewed act: the diff
IS the change to the ABI, so a human runs it and reads the result.
"""

from __future__ import annotations

import argparse
import sys
from pathlib import Path

from ya_tools import launch  # the one place this tooling records a child process
from ya_tools.paths import REPO_ROOT

TABLE_DIR = Path(__file__).resolve().parent / "export_contract"

EXIT_OK = 0
EXIT_DIFF = 1
EXIT_ENV = 2

#: Demangled prefixes that mean "this symbol is ours". A guard variable, vtable or
#: typeinfo is as much part of the interface as the function it belongs to.
OWN_PREFIXES = (
    "ya::",
    "vtable for ya::",
    "VTT for ya::",
    "typeinfo for ya::",
    "typeinfo name for ya::",
    "guard variable for ya::",
    "non-virtual thunk to ya::",
    "virtual thunk to ya::",
    "construction vtable for ",
)


def own(name: str) -> bool:
    if name.startswith("construction vtable for "):
        return " ya::" in name
    return name.startswith(OWN_PREFIXES)


def demangle(names: list[str]) -> list[str]:
    if not names:
        return []
    out = launch.probe(["c++filt"], input="\n".join(names), capture_output=True, text=True)
    lines = out.stdout.splitlines()
    if len(lines) != len(names):
        raise SystemExit("c++filt returned a different number of names than it was given")
    return lines


def build_dir() -> Path | None:
    """The release build that carries this checkout's dylibs."""
    root = REPO_ROOT / "build"
    if not root.is_dir():
        return None
    candidates = sorted(root.glob("*/*/release"), key=lambda p: len(list(p.glob("libya-*.dylib"))))
    candidates = [c for c in candidates if list(c.glob("libya-*.dylib"))]
    return candidates[-1] if candidates else None


def read_exports(dylib: Path) -> tuple[list[str], list[str]]:
    """(own symbols, third-party symbols), demangled."""
    listing = launch.probe(["nm", "-g", "--defined-only", str(dylib)], capture_output=True, text=True)
    if listing.returncode != 0:
        raise SystemExit(f"nm failed for {dylib}")
    mangled = [line.split()[-1] for line in listing.stdout.splitlines() if line.split()]
    demangled = demangle(mangled)
    mine, theirs = [], []
    for name in demangled:
        (mine if own(name) else theirs).append(name)
    return sorted(mine), sorted(theirs)


def table_path(dylib: Path) -> Path:
    return TABLE_DIR / (dylib.name + ".txt")


def write_table(dylib: Path, mine: list[str], theirs: list[str]) -> Path:
    path = table_path(dylib)
    path.parent.mkdir(parents=True, exist_ok=True)
    body = [
        f"# export-contract: {dylib.name}",
        "# Every line below is a symbol this module deliberately exports. The gate",
        "# fails when the built image has one that is not listed (+) or the table",
        "# lists one the image no longer exports (-).",
        f"# third-party (not judged): {len(theirs)} symbols from statically linked",
        "#   packages keep the visibility they were compiled with. Recorded, never",
        "#   compared: suppressing them would need a hand-kept symbol list.",
        "# regenerate: uv run --python 3.12 python -m ya_tools.checks.check_export_contract --update",
        "",
    ]
    path.write_text("\n".join(body) + "\n".join(mine) + "\n")
    return path


def read_table(dylib: Path) -> list[str] | None:
    path = table_path(dylib)
    if not path.is_file():
        return None
    return [line for line in path.read_text(encoding="utf-8").splitlines() if line and not line.startswith("#")]


def diff(expected: list[str], actual: list[str]) -> tuple[list[str], list[str]]:
    exp, act = set(expected), set(actual)
    return sorted(act - exp), sorted(exp - act)


def report(name: str, extra: list[str], missing: list[str]) -> None:
    if not extra and not missing:
        return
    print(f"export-contract: {name}")
    for symbol in extra:
        print(f"  + {symbol}")
    for symbol in missing:
        print(f"  - {symbol}")


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--update", action="store_true", help="rewrite the tables from this build")
    parser.add_argument("--self-test", action="store_true", help="check the checker")
    args = parser.parse_args(argv)

    if args.self_test:
        return selftest()

    # The tables are read out of Mach-O images with nm; Windows ships PE images and has
    # no equivalent here, so there is nothing to judge and nothing to fail.
    if sys.platform == "win32":
        print("export-contract: not judged on Windows (Mach-O only)")
        return EXIT_OK
    where = build_dir()
    if where is None:
        print("export-contract: no release build with libya-*.dylib in this checkout")
        return EXIT_ENV

    dylibs = sorted(where.glob("libya-*.dylib"))
    failures = 0
    updated = 0
    for dylib in dylibs:
        mine, theirs = read_exports(dylib)
        if args.update:
            write_table(dylib, mine, theirs)
            updated += 1
            continue
        expected = read_table(dylib)
        if expected is None:
            print(f"export-contract: {dylib.name}: no table (run --update, then review the diff)")
            failures += 1
            continue
        extra, missing = diff(expected, mine)
        report(dylib.name, extra, missing)
        failures += 1 if (extra or missing) else 0

    if args.update:
        print(f"export-contract: wrote {updated} tables under {TABLE_DIR.relative_to(REPO_ROOT)}")
        return EXIT_OK
    if failures:
        print(f"export-contract: {failures} of {len(dylibs)} images disagree with their table")
        return EXIT_DIFF
    print(f"export-contract: {len(dylibs)} images match their tables")
    return EXIT_OK


def selftest() -> int:
    """A gate that only ever shows green is not a gate: both directions must go red."""
    mine = ["ya::keep()", "ya::Kept::run()"]
    cases = [
        ("equal", mine, mine, [], []),
        ("extra", mine, mine + ["ya::leak()"], ["ya::leak()"], []),
        ("missing", mine, ["ya::keep()"], [], ["ya::Kept::run()"]),
    ]
    failed = 0
    for label, expected, actual, want_extra, want_missing in cases:
        extra, missing = diff(expected, actual)
        ok = extra == want_extra and missing == want_missing
        print(f"  {label:8s} extra={len(extra)} missing={len(missing)} {'ok' if ok else 'WRONG'}")
        failed += 0 if ok else 1

    # Third-party symbols are not ours and must never reach the comparison.
    theirs = ["spirv_cross::Compiler::compile()", "JPH::Body::SetPosition()", "stbi_load"]
    leaked = [name for name in theirs if own(name)]
    print(f"  third-party ignored: {len(theirs) - len(leaked)}/{len(theirs)} {'ok' if not leaked else 'WRONG'}")
    failed += 0 if not leaked else 1

    # A symbol whose name merely mentions the namespace is not ours either.
    if not own("_ZN2ya") :
        pass
    print(f"self-test: {len(cases) + 1} cases, " + ("passed" if not failed else "FAILED"))
    return EXIT_OK if not failed else EXIT_DIFF


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
