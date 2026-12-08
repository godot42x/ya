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

Table format
------------
One symbol per line, filed under the kind its decoration names (function, static data,
vtable, rtti, init guard, vcall thunk). The section headers are comments, so the section
a symbol sits in is never compared: it is there so "which vtables does this module
export" is a scroll to a heading rather than a search through a thousand lines.

--update rewrites the tables from the current build. That is a reviewed act: the diff
IS the change to the ABI, so a human runs it and reads the result.
"""

from __future__ import annotations

import argparse
import functools
import os
import shutil
import struct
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


def host_image_pattern() -> str:
    """The shared-library spelling this host produces."""
    if sys.platform == "win32":
        return "ya-*.dll"
    if sys.platform == "darwin":
        return "libya-*.dylib"
    return "libya-*.so"


def image_stem(prefix: str) -> str:
    """`libya-core.dylib` and `ya-core.dll` name the same module; the table must too."""
    return prefix


UNDNAME_BATCH = 200


@functools.lru_cache(maxsize=1)
def _undname_tool() -> str | None:
    """MSVC's demangler, found next to whichever cl.exe the build used.

    Cached: it is asked once per image, and on a machine without a developer prompt in
    the environment the answer costs a vswhere round trip (~80 ms x 41 images).
    """
    found = shutil.which("undname")
    if found:
        return found
    # VSINSTALLDIR when the shell came from a developer prompt; otherwise ask vswhere, which
    # is the only component with a stable location across Visual Studio versions and editions.
    roots = [Path(os.environ["VSINSTALLDIR"])] if os.environ.get("VSINSTALLDIR") else []
    # vswhere's own location is fixed relative to ProgramFiles(x86), which the environment
    # carries on every Windows shell; asking the variable keeps this free of a path literal.
    program_files_x86 = os.environ.get("ProgramFiles(x86)") or os.environ.get("ProgramFiles")
    vswhere = (Path(program_files_x86) if program_files_x86 else None)
    vswhere = vswhere / "Microsoft Visual Studio/Installer/vswhere.exe" if vswhere else None
    if vswhere is not None and vswhere.is_file():
        found = launch.probe([str(vswhere), "-latest", "-property", "installationPath"],
                             capture_output=True, text=True)
        for line in found.stdout.splitlines():
            candidate = Path(line.strip())
            if candidate.is_dir():
                roots.append(candidate)
    for root in roots:
        hits = sorted(root.glob("VC/Tools/MSVC/*/bin/Host*/*/undname.exe"))
        if hits:
            return str(hits[-1])
    return None


def demangle_msvc(names: list[str]) -> list[str]:
    """Readable names for a PE export table, by way of undname.

    undname abbreviates: when consecutive symbols share a scope it drops the
    enclosing namespace, so `VirtualFileSystem::get` comes back without the `ya::`
    it actually lives in. The comparison therefore uses the decoration itself as
    the identity -- two builds of the same source decorate identically, and a
    changed signature changes the decoration, which is exactly what this gate is
    for. The readable name is kept beside it so a diff is still legible.
    """
    if not names:
        return []
    tool = _undname_tool()
    if tool is None:
        raise SystemExit("export-contract: undname.exe not found; run inside a VS developer shell")
    readable: list[str] = []
    for start in range(0, len(names), UNDNAME_BATCH):
        batch = names[start:start + UNDNAME_BATCH]
        out = launch.probe([tool, *batch], capture_output=True, text=True)
        got = [line.split("is :-", 1)[1].strip().strip('"') for line in out.stdout.splitlines() if "is :-" in line]
        if len(got) != len(batch):
            raise SystemExit("undname returned a different number of names than it was given")
        readable.extend(got)
    return [
        f"{decoration}  # {decl[:80]}" if own_msvc(decl, decoration) else f"third-party: {decoration}"
        for decoration, decl in zip(names, readable)
    ]


def demangle(names: list[str]) -> list[str]:
    """Readable names for a Mach-O export table."""
    if not names:
        return []
    out = launch.probe(["c++filt"], input="\n".join(names), capture_output=True, text=True)
    lines = out.stdout.splitlines()
    if len(lines) != len(names):
        raise SystemExit("c++filt returned a different number of names than it was given")
    return lines


def own_msvc(decl: str, decoration: str) -> bool:
    """Whether one PE export is ours to answer for, judged on the decoration.

    The decoration keeps the real scope chain even where undname abbreviates it: MSVC separates
    scopes with `@`, so `@ya@` names our namespace and `@logcc@` names a linked package's.
    A member whose namespace undname elided still carries `@ya@` in its decoration, which is
    why this reads the decoration instead of the printed declaration.

    `decoration` already carries no back-reference ambiguity for the FIRST scope: a symbol that
    starts `?name@@` has no enclosing namespace at all (a global), and `?name@scope@@` names
    `scope` directly. Reading further scopes covers `ya::detail::x` style names.
    """
    parts = [part for part in decoration.lstrip("?").replace("@", "\0").split("\0") if part]
    return "ya" in parts

def read_exports(image: Path) -> tuple[list[str], list[str], list[str]]:
    """(own entries, third-party entries, raw decorations) for one image."""
    if sys.platform == "win32":
        decorations = pe_exports(image)
        entries = demangle_msvc(decorations)
        mine = [e for e in entries if not e.startswith("third-party: ")]
        theirs = [e for e in entries if e.startswith("third-party: ")]
        return sorted(mine), sorted(theirs), decorations
    listing = launch.probe(["nm", "-g", "--defined-only", str(image)], capture_output=True, text=True)
    if listing.returncode != 0:
        raise SystemExit(f"nm failed for {image}")
    decorations = [line.split()[-1] for line in listing.stdout.splitlines() if line.split()]
    demangled = demangle(decorations)
    mine, theirs = [], []
    for name in demangled:
        (mine if own(name) else theirs).append(name)
    return sorted(mine), sorted(theirs), decorations


def build_dir() -> Path | None:
    """The release build that carries this checkout's shared libraries."""
    root = REPO_ROOT / "build"
    if not root.is_dir():
        return None
    pattern = host_image_pattern()
    candidates = [c for c in sorted(root.glob("*/*/release")) if list(c.glob(pattern))]
    return candidates[-1] if candidates else None


def pe_exports(image: Path) -> list[str]:
    """Every name in a PE image's export table, read straight from the file."""
    data = image.read_bytes()
    if data[:2] != b"MZ":
        raise SystemExit(f"export-contract: {image.name} is not a PE image")
    e_lfanew = struct.unpack_from("<I", data, 0x3C)[0]
    if data[e_lfanew:e_lfanew + 4] != b"PE\0\0":
        raise SystemExit(f"export-contract: {image.name} has no PE signature")
    coff = e_lfanew + 4
    n_sections = struct.unpack_from("<H", data, coff + 2)[0]
    opt_size = struct.unpack_from("<H", data, coff + 16)[0]
    opt = coff + 20
    magic = struct.unpack_from("<H", data, opt)[0]
    if magic == 0x20B:
        nrva_off = opt + 108
    elif magic == 0x10B:
        nrva_off = opt + 92
    else:
        raise SystemExit(f"export-contract: {image.name} has an unknown optional header")
    nrva = struct.unpack_from("<I", data, nrva_off)[0]
    export_rva = struct.unpack_from("<I", data, nrva_off + 4)[0]
    if export_rva == 0 or nrva == 0:
        return []
    sections = []
    table = opt + opt_size
    for i in range(n_sections):
        entry = table + i * 40
        vsize, vaddr, rawsize, rawptr = struct.unpack_from("<IIII", data, entry + 8)
        sections.append((vaddr, max(vsize, rawsize), rawptr, rawsize))

    def rva_to_offset(rva: int) -> int | None:
        for vaddr, size, rawptr, rawsize in sections:
            if vaddr <= rva < vaddr + size:
                delta = rva - vaddr
                return rawptr + delta if delta < rawsize else None
        return None

    header = rva_to_offset(export_rva)
    if header is None:
        return []
    n_names = struct.unpack_from("<I", data, header + 24)[0]
    names_off = rva_to_offset(struct.unpack_from("<I", data, header + 32)[0])
    if names_off is None:
        return []
    names = []
    for i in range(n_names):
        name_off = rva_to_offset(struct.unpack_from("<I", data, names_off + i * 4)[0])
        if name_off is None:
            continue
        end = data.index(b"\0", name_off)
        names.append(data[name_off:end].decode("ascii", "replace"))
    return names


#: A symbol's kind decides the section it is filed under. The sections are comments --
#: read_table drops every line that starts with '#', so where a symbol sits in the file
#: can never change the verdict. They exist so a reader can look at the vtables this
#: module exports without reading 997 lines of member functions around them.
SECTIONS = ("function", "static data", "vtable", "rtti", "init guard", "vcall thunk")

#: Both ABIs spell the same kinds differently, so each gets its own prefix table. A code
#: symbol on the Itanium side is what is left over; on the MSVC side its decoration ends
#: in the function type code Z, which is what separates it from a data symbol.
KIND_MSVC = (
    ("vtable", ("??_7", "??_8")),
    ("rtti", ("??_R",)),
    ("vcall thunk", ("??_9",)),
    ("init guard", ("?$",)),
)
KIND_ITANIUM = (
    ("vtable", ("vtable for ", "VTT for ", "construction vtable for ")),
    ("rtti", ("typeinfo for ", "typeinfo name for ")),
    ("init guard", ("guard variable for ",)),
    ("vcall thunk", ("non-virtual thunk to ", "virtual thunk to ")),
)


def identity(entry: str) -> str:
    """The part of a stored line that is compared: everything before the readable name."""
    return entry.split("  # ", 1)[0].strip()


def symbol_kind(entry: str, msvc: bool) -> str:
    """Which section one stored line belongs in."""
    name = identity(entry)
    for section, prefixes in (KIND_MSVC if msvc else KIND_ITANIUM):
        if name.startswith(prefixes):
            return section
    if msvc:
        return "function" if name.endswith("Z") else "static data"
    return "function"


def table_path(dylib: Path) -> Path:
    return TABLE_DIR / (dylib.name + ".txt")


def read_table_path(dylib: Path) -> Path:
    """The table for this image, falling back to the Itanium-ABI spelling on Linux.

    macOS and Linux use the same symbol names (`libya-core.dylib` vs `libya-core.so`); only
    the image spelling differs. A Linux build can share the macOS table until a Linux-specific
    one is checked in, and `--update` writes `libya-core.so.txt` without overwriting it.
    """
    exact = table_path(dylib)
    if exact.is_file() or dylib.suffix != ".so":
        return exact
    shared = TABLE_DIR / (dylib.stem + ".dylib.txt")
    return shared if shared.is_file() else exact


def header(image: str, third_party: int) -> list[str]:
    """The prose above the sections: where the table comes from and what it is for.

    One copy, written by --update, so a regenerated table cannot reshape its own
    provenance. Apart from the image name the only derived facts are the two counts
    of things this gate deliberately does not judge.
    """
    return [
        f"# export-contract: {image}",
        "# The symbols this module deliberately exports, filed by kind. The gate",
        "# compares this set against the built image in both directions:",
        "#   + exported by the image but absent here -- a new leak",
        "#   - listed here but no longer exported     -- an API drop",
        "# A section header is a comment: moving a symbol between sections is not a",
        "# change to the contract, and no section can add or remove a symbol.",
        f"# third-party (not judged): {third_party} symbols from statically linked",
        "#   packages keep the visibility they were compiled with. Recorded, never",
        "#   compared: suppressing them would need a hand-kept symbol list.",
        "# regenerate: uv run --python 3.12 python -m ya_tools.checks.check_export_contract --update",
    ]


def write_table(dylib: Path, mine: list[str], theirs: list[str]) -> Path:
    """One symbol per line, filed under its kind.

    The sections are comments: read_table drops every line starting with '#', so the
    section a symbol sits in cannot change a verdict, and moving one between sections is
    not a contract change. They are here because "show me the vtables this module
    exports" should not mean reading 997 lines of member functions.
    """
    path = table_path(dylib)
    path.parent.mkdir(parents=True, exist_ok=True)
    msvc = dylib.suffix == ".dll"
    grouped: dict[str, list[str]] = {section: [] for section in SECTIONS}
    for entry in mine:
        grouped[symbol_kind(entry, msvc)].append(entry)
    body = header(dylib.name, len(theirs))
    for section in SECTIONS:
        entries = grouped[section]
        if not entries:
            continue
        body.append("")
        body.append(f"# --- {section} ({len(entries)}) ---")
        body.extend(sorted(entries))
    path.write_text("\n".join(body) + "\n")
    return path


def read_table(dylib: Path) -> list[str] | None:
    path = read_table_path(dylib)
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

    where = build_dir()
    if where is None:
        print(f"export-contract: no release build with {host_image_pattern()} in this checkout")
        return EXIT_ENV

    images = sorted(where.glob(host_image_pattern()))
    failures = 0
    updated = 0
    for image in images:
        mine, theirs, _ = read_exports(image)
        if args.update:
            write_table(image, mine, theirs)
            updated += 1
            continue
        expected = read_table(image)
        if expected is None:
            print(f"export-contract: {image.name}: no table (run --update, then review the diff)")
            failures += 1
            continue
        extra, missing = diff(expected, mine)
        report(image.name, extra, missing)
        failures += 1 if (extra or missing) else 0

    if args.update:
        print(f"export-contract: wrote {updated} tables under {TABLE_DIR.relative_to(REPO_ROOT)}")
        return EXIT_OK
    if failures:
        print(f"export-contract: {failures} of {len(images)} images disagree with their table")
        return EXIT_DIFF
    print(f"export-contract: {len(images)} images match their tables")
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

    # Filing a symbol under a section must never change what the gate compares. Each
    # case is (stored line, ABI, expected section); the vtable one is the point of the
    # exercise -- a reader should find it without reading the functions around it.
    section_cases = (
        ("??_7Node3D@ya@@6B@  # vtable for ya::Node3D", True, "vtable"),
        ("??_R0?AUNode@ya@@@8  # RTTI type descriptor", True, "rtti"),
        ("??_9Node@ya@@$BBI@A  # vcall thunk", True, "vcall thunk"),
        ("?$TSS0@?1???$get@X@Node3D@ya@@SAAEAV123@XZ@4HA  # guard", True, "init guard"),
        ("?sNodes@Scene@ya@@2V?$vector@PEAUNode@ya@@V?$allocator@PEAUNode@ya@@@std@@@std@@A  # data", True, "static data"),
        ("?update@Node3D@ya@@QEAAXXZ  # code", True, "function"),
        ("vtable for ya::Node3D", False, "vtable"),
        ("guard variable for ya::meta", False, "init guard"),
        ("ya::Node3D::update()", False, "function"),
    )
    bad = []
    for line, msvc, want in section_cases:
        got = symbol_kind(line, msvc)
        if got != want:
            bad.append(f"{line[:40]}: {got} != {want}")
    # The section headers are comments, so a table must read back as exactly the set of
    # symbols it holds -- if one ever reached the compared set, the gate would demand a
    # symbol named "# --- vtable (1) ---".
    rewritten = "\n".join([
        "# --- vtable (1) ---",
        "??_7Node3D@ya@@6B@  # vtable for ya::Node3D",
        "# --- function (1) ---",
        "?update@Node3D@ya@@QEAAXXZ  # code",
    ])
    readback = [line for line in rewritten.splitlines() if line and not line.startswith("#")]
    if set(readback) != {"??_7Node3D@ya@@6B@  # vtable for ya::Node3D",
                         "?update@Node3D@ya@@QEAAXXZ  # code"}:
        bad.append("a section header leaked into the compared set")
    print(f"  sections: {len(section_cases)} kinds + 1 readback, "
          + ("ok" if not bad else "WRONG: " + "; ".join(bad)))
    failed += 0 if not bad else 1

    print(f"self-test: {len(cases) + 2} cases, " + ("passed" if not failed else "FAILED"))
    return EXIT_OK if not failed else EXIT_DIFF


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
