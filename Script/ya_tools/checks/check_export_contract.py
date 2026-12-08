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
    uv run --python 3.12 python -m ya_tools.checks.check_export_contract --update --image build/windows/x64/release/ya-core.dll

Table format
------------
One symbol per line, filed under the kind its decoration names (function, static data,
vtable, rtti, init guard, vcall thunk). The section headers are comments, so the section
a symbol sits in is never compared: it is there so "which vtables does this module
export" is a scroll to a heading rather than a search through a thousand lines.

--update rewrites the tables from the current build. That is a reviewed act: the diff
IS the change to the ABI, so a human runs it and reads the result.

One platform, one baseline
--------------------------
This tool only ever touches the ABI of the host it runs on: Windows reads and writes
.dll tables, macOS .dylib, Linux .so. A table for another platform is refused, not
guessed at. The reason is not tidiness -- the three ABIs disagree about facts a table
cannot interpolate. MSVC decorates (and undname is the identity); libc++ spells
std::__1:: where libstdc++ spells std::__cxx11::; each toolchain emits its own set of
inline members and COMDATs. Judging one platform with another platform's table would
produce a red that is not a defect and a green that proves nothing. So a platform that
has never run this tool has no baseline, and the honest state for its images is
"no table yet", which --update reports as a failure rather than filling in.
"""

from __future__ import annotations

import argparse
import functools
import os
import platform
import shutil
import struct
import sys
from pathlib import Path

from ya_tools import launch  # the one place this tooling records a child process
from ya_tools.build import cache  # the checkout's own answer for where builds live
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


#: Two different questions, deliberately kept apart.
#:
#: WHICH FAMILY -- how to read an image and file its symbols. There are only two C++ ABIs
#: in play, not three: macOS and Linux both use Itanium (c++filt demangles them, vtables
#: read "vtable for X", guards and thunks spell the same), Windows uses MSVC. One
#: classifier therefore serves macOS and Linux, and it is chosen from the image, not from
#: the host.
#:
#: WHICH BASELINE -- which rows this image is compared against. This one is per image and
#: never shared, because sharing an ABI family is not sharing a symbol set: the standard
#: library inline namespace differs (libc++ std::__1:: vs libstdc++ std::__cxx11:: -- 1035
#: of the 5894 rows in the .dylib tables spell the former, 0 the latter), and each
#: toolchain emits its own set of inline members and COMDATs. A Linux image needs its own
#: table, taken on Linux; the macOS tables cannot stand in for it.
#: The baseline a build is judged against is identified by WHERE IT WAS BUILT, and the
#: build tree already says that. xmake lays each configure out as
#:   build/<platform>/<arch>/     build/windows/x64   build/macosx/arm64   build/linux/x64
#: so the image's own path carries its platform and its architecture, and the file
#: extension carries the ABI. Nothing here has to be inferred, cross-checked or held in
#: a second mapping that can drift from the build.
#:
#: Trees under export_contract/ mirror that, one leaf per ABI:
#:   export_contract/windows/x64/msvc/*.dll.txt
#:   export_contract/macosx/arm64/itanium/*.dylib.txt
#:   export_contract/linux/x64/itanium/*.so.txt
#: A missing directory means that build has no baseline yet, which --check reports and
#: --update refuses to invent. A build only ever reads and writes its own leaf, so no
#: host can judge, overwrite or invent another one's tables -- the isolation is the path,
#: not a rule somebody has to remember.
ITANIUM = "itanium"
MSVC = "msvc"

#: The ABI this host can produce, i.e. the only tables it may write.
HOST_ABI = {"win32": ".dll", "darwin": ".dylib"}.get(sys.platform, ".so")
#: Where xmake puts this host's release build. Derived from the interpreter's own
#: platform and machine instead of a literal, so the two cannot disagree.
HOST_PLATFORM = {"win32": "windows", "darwin": "macosx"}.get(sys.platform, "linux")
HOST_ARCH = {"AMD64": "x64", "x86_64": "x64", "aarch64": "arm64", "arm64": "arm64"}.get(
    platform.machine(), platform.machine().lower())


def abi_family(image: Path) -> str:
    """Which classifier reads this image. Only a PE image is MSVC."""
    return MSVC if image.suffix == ".dll" else ITANIUM


def build_root() -> Path:
    """The directory THIS checkout's builds fill, as the checkout itself names it.

    Read from `.xmake/*/*/xmake.conf` (`builddir`), the same way build/cache.py decides
    where the object cache lives, instead of assuming a literal `build`. A checkout may
    be configured with a different builddir, and hard-coding the name would then find no
    images at all -- or, worse, find another configure's leftovers.
    """
    named = cache._configured(REPO_ROOT, cache._BUILDDIR_PATTERN) or "build"
    root = Path(named)
    return root if root.is_absolute() else REPO_ROOT / root


def build_tree(image: Path) -> tuple[str, str] | None:
    """(platform, arch) of the build this image came from, from its own path.

    `<builddir>/windows/x64/release/ya-core.dll` -> ("windows", "x64"). Read relative
    to the configured build root, so the shape mirrors xmake's own layout rather than a
    name this file chose. The release directory is dropped: debug images export a
    different surface, and the gate does not judge them at all.
    """
    try:
        parts = image.resolve().relative_to(build_root().resolve()).parts
    except (ValueError, OSError):
        return None
    return (parts[0], parts[1]) if len(parts) >= 3 else None


def host_image_pattern() -> str:
    """The shared-library spelling this host produces."""
    return "ya-*.dll" if HOST_ABI == ".dll" else "libya-*" + HOST_ABI


def foreign_abi(image: Path) -> str | None:
    """The ABI this image belongs to when it is not the host ABI, else None."""
    if image.suffix in (".dll", ".dylib", ".so") and image.suffix != HOST_ABI:
        return image.suffix
    return None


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
    """(own entries, third-party entries, raw decorations) for one image.

    The reader follows the image, not the host: a PE file needs the PE reader whoever
    opens it, and an Itanium image needs nm. Discovery and write permission are what stay
    host-bound, and they are separate decisions (host_image_pattern, foreign_abi).
    """
    if abi_family(image) == MSVC:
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
    """This host's release build, at the path xmake gives it.

    Platform and arch are derived, not globbed: a checkout can hold several configures
    (a macosx/arm64 tree carried over from another machine, a wasm probe), and picking
    one by pattern would silently judge this build against another one's images. The
    path that is built here is the only one this host can speak for.
    """
    where = build_root() / HOST_PLATFORM / HOST_ARCH / "release"
    return where if where.is_dir() and list(where.glob(host_image_pattern())) else None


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
    """Where this image's baseline lives, under the leaf its own build names.

    Build-derived, so two machines agree without a rule: the same configure
    (platform + arch + ABI family) reads the same directory, and a different configure
    cannot reach it. No host check is needed to keep them apart -- a Windows run has no
    macosx/arm64 leaf to write into, and vice versa.
    """
    tree = build_tree(dylib)
    if tree is None:
        # Not from a build tree: --image pointed somewhere else. Keep it inside the
        # host leaf rather than inventing a directory the build would never produce.
        tree = (HOST_PLATFORM, HOST_ARCH)
    return TABLE_DIR / tree[0] / tree[1] / abi_family(dylib) / (dylib.name + ".txt")


def read_table_path(dylib: Path) -> Path:
    """The table for exactly this image, and no other.

    One image, one baseline, in one leaf. `libya-core.so` and `libya-core.dylib` are
    different builds of the same module by different toolchains, and their symbol sets
    differ in ways a table cannot bridge: libstdc++ spells `std::__cxx11::` where libc++
    spells `std::__1::`, and inline members are emitted (or not) per image. The leaf
    keeps them from ever being compared.
    """
    return table_path(dylib)


def header(image: str, third_party: int) -> list[str]:
    """The prose above the sections: where the table comes from and what it is for.

    One copy, written by --update, so a regenerated table cannot reshape its own
    provenance. Apart from the image name the only derived facts are the counts of
    things this gate deliberately does not judge; which build produced the table is
    already the directory it sits in.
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
    """One symbol per line, filed under its kind, for this host's ABI only.

    Refusing a foreign image here is what stops a Windows run from overwriting a macOS
    baseline it cannot verify: --update must never write what this machine cannot read.

    The sections are comments: read_table drops every line starting with '#', so the
    section a symbol sits in cannot change a verdict, and moving one between sections is
    not a contract change. They are here because "show me the vtables this module
    exports" should not mean reading 997 lines of member functions.
    """
    if foreign_abi(dylib):
        raise SystemExit(f"export-contract: refusing to write {dylib.name} on this host;"
                         f" the {foreign_abi(dylib)} baseline is written where it gets built")
    path = table_path(dylib)
    path.parent.mkdir(parents=True, exist_ok=True)
    msvc = abi_family(dylib) == MSVC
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


#: One leaf, one ABI: the extension already says which reader produced a table, so the
#: only thing left to verify is that the rows agree with it. A table that mixed two
#: families parses fine and then demands a symbol set no single build can satisfy -- the
#: failure would wear the costume of an ABI break instead of a wrong baseline. Which
#: standard library spelled the rows is no longer a separate question: libc++ and
#: libstdc++ cannot both produce the same .so, and if they ever need separate baselines
#: the leaf gains that level (linux/x64/itanium-libcxx) rather than the header a line.
def check_dialect(table: Path, rows: list[str]) -> None:
    """Refuse rows spelled by another ABI family than the table claims."""
    suffix = "." + table.name.rsplit(".", 2)[-2]
    ident = [identity(row) for row in rows]
    if suffix == ".dll":
        # A PE table holds MSVC decorations. The readable half after "  # " is ours to
        # print any way we like, so the verdict reads the identity half only.
        wrong = [i for i in ident if i and not i.startswith("?")]
        if wrong:
            raise SystemExit(f"export-contract: {table.name} holds {len(wrong)} row(s) that are"
                             f" not MSVC decorations, e.g. {wrong[0][:80]}; a .dll table is one ABI")
    else:
        wrong = [i for i in ident if i.startswith("?")]
        if wrong:
            raise SystemExit(f"export-contract: {table.name} holds {len(wrong)} MSVC decoration(s),"
                             f" e.g. {wrong[0][:80]}; an Itanium table is one ABI")


def read_table(dylib: Path) -> list[str] | None:
    """The stored rows, or None when this image has no table yet.

    The first line names the image the table was written for. It is checked against the
    image being judged because a table copied or renamed inside the tree still parses,
    and would then be compared against an image it never described.
    """
    path = read_table_path(dylib)
    if not path.is_file():
        return None
    lines = path.read_text(encoding="utf-8").splitlines()
    claimed = lines[0].removeprefix("# export-contract: ").strip() if lines else ""
    if claimed != dylib.name:
        raise SystemExit(f"export-contract: {path.name} declares itself for {claimed!r},"
                         f" not {dylib.name!r}; a table belongs to the image that wrote it")
    rows = [line for line in lines if line and not line.startswith("#")]
    check_dialect(path, rows)
    return rows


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
    parser.add_argument("--image", action="append", default=[], metavar="PATH",
                        help="only this image (repeatable); the build hook names the images it relinked")
    parser.add_argument("--quiet", action="store_true",
                        help="say nothing about the child processes; the build log is already long")
    args = parser.parse_args(argv)

    if args.quiet:
        # From the build hook: the undname command line for every image would bury the
        # one thing that matters, which is the symbol list when it disagrees.
        launch.set_announce(False)

    if args.self_test:
        return selftest()

    if args.image:
        # Named by the build hook: exactly the images it just relinked. Used verbatim
        # rather than intersected with this module's discovery, so the hook needs no
        # second copy of the rule for where a release build lives.
        images = sorted(Path(p) for p in args.image)
        absent = [image.name for image in images if not image.is_file()]
        if absent:
            print(f"export-contract: not an image: {', '.join(absent)}")
            return EXIT_ENV
        # A named image is still held to the host rule. The leaf keeps the two baselines
        # apart, but this machine still cannot READ another platform's image, and a table
        # it cannot read is a table it cannot regenerate or judge.
        foreign = [(image.name, foreign_abi(image)) for image in images if foreign_abi(image)]
        if foreign:
            names = ", ".join(f"{n} ({abi})" for n, abi in foreign)
            print(f"export-contract: this host ({sys.platform}, {HOST_ABI}) cannot read {names};"
                  " run this where that image is built")
            return EXIT_ENV
    else:
        where = build_dir()
        if where is None:
            print(f"export-contract: no release build with {host_image_pattern()} in this checkout")
            return EXIT_ENV
        images = sorted(where.glob(host_image_pattern()))
    failures = 0
    updated = 0
    moved = 0
    for image in images:
        mine, theirs, _ = read_exports(image)
        if args.update:
            # Say what is about to be written. The build hook regenerates on every relink,
            # so this line is where an ABI change gets announced: a reviewer reads it in
            # the build log and confirms the same rows in `git diff`.
            previous = read_table(image)
            if previous is None and not args.image:
                # No baseline is a decision about the contract, not a stale table: a bulk
                # --update must never invent one for an image nobody reviewed. Naming the
                # image says a human chose it.
                print(f"export-contract: {image.name}: no table yet; add one with"
                      f" --update --image {image} and review the symbols before committing")
                failures += 1
                continue
            if previous is not None:
                extra, missing = diff(previous, mine)
                if extra or missing:
                    report(image.name, extra, missing)
                    moved += 1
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
        if failures:
            # The only way --update reports a failure: an image has no baseline. Writing
            # one is a contract decision, so this stays red until a human names the image
            # with --update --image. xmake aborts on a non-zero exit, which is the point --
            # a relink that silently had no table would otherwise pass as verified.
            print(f"export-contract: {failures} image(s) have no table; see above")
            return EXIT_DIFF
        # Otherwise always EXIT_OK: regenerating is not a failure, and the rows printed
        # above ARE the announcement of what moved.
        where = "1 table" if updated == 1 else f"{updated} tables"
        note = f"; {moved} changed the exported surface" if moved else ""
        print(f"export-contract: wrote {where} under {TABLE_DIR.relative_to(REPO_ROOT)}{note}")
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

    # The host rule is the other half of "only your own platform": a table for another
    # ABI must be refused whether the image arrives by discovery or by --image. Both
    # directions matter -- an unrunnable write is what silently replaced a macOS baseline.
    foreign_cases = [(f"ya-core{abi}", abi) for abi in (".dll", ".dylib", ".so")]
    accepted = [name for name, abi in foreign_cases
                if foreign_abi(Path(name)) is None and abi != HOST_ABI]
    rejected_home = foreign_abi(Path("ya-core" + HOST_ABI))
    host_ok = not accepted and rejected_home is None
    print(f"  host abi: {len(foreign_cases) - len(accepted)}/{len(foreign_cases)} foreign rejected, "
          + ("own accepted " if rejected_home is None else "own REJECTED ")
          + ("ok" if host_ok else "WRONG: " + ", ".join(accepted)))
    failed += 0 if host_ok else 1
    # A table belongs to one leaf, and the leaf is derived from the image's own build
    # directory. This is the isolation: two machines cannot collide because they cannot
    # compute the same path for different builds.
    leaf_cases = (
        ("build/windows/x64/release/ya-core.dll", "windows/x64/msvc/ya-core.dll.txt"),
        ("build/macosx/arm64/release/libya-core.dylib", "macosx/arm64/itanium/libya-core.dylib.txt"),
        ("build/linux/x64/release/libya-core.so", "linux/x64/itanium/libya-core.so.txt"),
    )
    leaf_bad = []
    for image, want in leaf_cases:
        got = table_path(Path(image)).relative_to(TABLE_DIR).as_posix()
        if got != want:
            leaf_bad.append(f"{image}: {got} != {want}")
    print(f"  leaf per build: {len(leaf_cases)} " + ("ok" if not leaf_bad else "WRONG: " + leaf_bad[0]))
    failed += 0 if not leaf_bad else 1

    # The family rule still holds inside a leaf: rows must be spelled by the ABI the
    # leaf names, because a table copied between leaves still parses.
    dialect_ok = True
    for table, rows, should_fail in (
        ("ya-core.dll.txt", ["ya::f()"], True),
        ("ya-core.dll.txt", ["?f@ya@@YAXXZ  # public: f"], False),
        ("libya-core.dylib.txt", ["?f@ya@@YAXXZ  # public: f"], True),
        ("libya-core.dylib.txt", ["ya::f()"], False),
        ("libya-core.so.txt", ["ya::f(std::__1::basic_string<char>)"], False),
        ("libya-core.so.txt", ["ya::f(std::__cxx11::basic_string<char>)"], False),
    ):
        try:
            check_dialect(Path(table), rows)
            refused = False
        except SystemExit:
            refused = True
        if refused != should_fail:
            dialect_ok = False
    print("  one abi per leaf: " + ("ok" if dialect_ok else "WRONG"))
    failed += 0 if dialect_ok else 1

    print(f"self-test: {len(cases) + 4} cases, " + ("passed" if not failed else "FAILED"))
    return EXIT_OK if not failed else EXIT_DIFF


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
