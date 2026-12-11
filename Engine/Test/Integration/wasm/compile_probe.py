#!/usr/bin/env python3
"""Compile the engine's wasm closure for wasm with em++ and report what does not build.

Why this exists: a real "xmake f -p wasm" needs every package resolved for wasm, and several of them
have no wasm build at all (host tooling, Vulkan SDK) or need a network this box does not always have.
That blocks the *build system*, not the question a porting spike actually asks -- "does this source tree
compile against Emscripten's libc and headers". This script answers that second question directly: it
takes the flags xmake already produced for the host build (compile_commands.json), drops the host-only
ones, and compiles translation units with em++.

A module that passes here still has to be wired into a real wasm build later; a module that fails here
has a defect that no build-system work would fix.

The unit of measurement is the **target**, not the directory. Membership and flags come from the same
compile_commands entry: xmake writes one command per target, the -o path names it, and a unity target
lists its sources in the generated unity file. A translation unit that no swept target owns is not
counted at all -- neither as a pass nor as a known failure -- because compiling it with some other
target's flags measures this probe instead of the platform (that is how Resource/Import and Resource/Ktx
turned into "regressions": their own include roots were not on the line, so their own headers looked
missing).

Four things beyond a plain sweep:

  * a declared capability surface. A wasm build has no Vulkan SDK, no desktop GL/glad, no asio, no
    libktx and no spirv-cross: those include roots and the backend verdict defines are removed before
    em++ runs, and the targets that are those capabilities (see HELD_OUT_TARGETS) are not swept. A TU
    that still needs one of them fails with the missing header, which is what the platform gate in the
    build files exists to prevent -- the same defect arrived four times in one afternoon (see
    .agents/plan/opengl-backend/progress.md).
  * a thread audit. A wasm link has no pthreads, so std::thread there does not degrade: it aborts at run
    time ("thread constructor failed"). Such a TU *compiles*, so a compile sweep cannot see it -- this reads
    the preprocessed TU instead and fails on std::thread/std::jthread/std::async that survive the platform's
    own `#if` regions. Observing a thread (std::thread::id, this_thread::get_id, hardware_concurrency) is not
    flagged: it creates nothing and is legal everywhere.
  * a result cache (build/wasm_probe/cache.json) keyed by (target, TU, that target's flags). A passing TU
    records the dependency list em++ emitted with -MMD and the next run stats those files. Adding a
    target therefore adds rows instead of invalidating the tree: other targets' keys do not mention it.
  * a threshold against a checked-in baseline (Engine/Test/Integration/wasm/wasm_baseline.json), one row per
    target. The gate fails when a TU that compiled stops compiling, and names the target and the TU. It
    never rewrites the baseline; --update-baseline is the deliberate act, reviewed with the change that
    moved the numbers.
  * a staleness check on that database. It is a function of the build scripts and the configure, so a
    database generated before an option started emitting a define (YA_SHARED tracks ya_linkage) or
    before a module's xmake.lua added a source describes a build that no
    longer exists: the failures read as a regression and the missing target reads as a shrunken set. The
    probe refuses such a database by name instead of measuring it, names the define or the build input
    that moved, and can regenerate it itself (--refresh, which the ci gates cell passes). It regenerates
    only when that decision says stale, so an unchanged tree runs no xmake at all.

Usage:
    uv run --python 3.12 python Engine/Test/Integration/wasm/compile_probe.py              # Core (the default)
    uv run --python 3.12 python Engine/Test/Integration/wasm/compile_probe.py RHI ECS
    uv run --python 3.12 python Engine/Test/Integration/wasm/compile_probe.py --all-cpu
    uv run --python 3.12 python Engine/Test/Integration/wasm/compile_probe.py --gate        # what ./ya ci runs
    uv run --python 3.12 python Engine/Test/Integration/wasm/compile_probe.py --all-cpu --update-baseline
    uv run --python 3.12 python Engine/Test/Integration/wasm/compile_probe.py --list-targets
    uv run --python 3.12 python Engine/Test/Integration/wasm/compile_probe.py --all-cpu --include-held-out
    uv run --python 3.12 python Engine/Test/Integration/wasm/compile_probe.py --gate --database /tmp/db.json
    uv run --python 3.12 python Engine/Test/Integration/wasm/compile_probe.py --gate --refresh  # regenerate first

The emsdk is found through EMSDK, or at ../emsdk next to the repository. em++ is a python program and
emcc refuses anything under 3.10 (Xcode's python3 is 3.9). The resolution and the child environment it
produces now live in Script/ya_tools/build/wasm.py -- one implementation, shared with the product
package path -- and it hands the interpreter over as EMSDK_PYTHON *and* as the first python3 on the
child PATH. Both, because the generated emcc/em++ launchers read EMSDK_PYTHON but fall back to
`command -v python3`: that fallback is what made the gate depend on the ambient PATH, and it is why a
run could pass at 19:31 and fail an hour later without a code change.
"""

from __future__ import annotations

import argparse
import datetime
import hashlib
import json
import os
import re
import shlex
import subprocess
import sys
from ya_tools import launch  # the one place this tooling records a child process
import tempfile
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

REPO = Path(__file__).resolve().parents[4]
BASELINE = Path(__file__).resolve().parent / "wasm_baseline.json"
CACHE_FILE = REPO / "build" / "wasm_probe" / "cache.json"

# The build package owns the toolchain resolution and the wasm environment; this probe is a
# consumer of both, like ./ya is. Two copies of "which python may em++ use" is how a gate and a
# product end up disagreeing about the same machine.
SCRIPT_DIR = REPO / "Script"
if str(SCRIPT_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPT_DIR))
from ya_tools.build import wasm  # noqa: E402  (after sys.path: a script, not a package)

# Modules that are pure CPU (no GPU backend in their closure) and therefore candidates for a wasm build.
CPU_MODULES = ["Core", "RHI", "ECS", "Resource", "Scene", "Hierarchy", "App"]

# Targets a wasm build does not compile, by capability rather than by path. They are held out of the
# sweep on purpose: their TUs are not counted as passes and not as known failures, because their own
# include roots and capability predicates are not part of the wasm closure. Measuring one is still
# possible (--include-held-out) but it is then a separate row, not a claim about the platform.
HELD_OUT_TARGETS = {
    "ya-rhi-vulkan": "host Vulkan backend: no Vulkan SDK and no GPU backend in a wasm build",
    "ya-resource-import": "authoring importers (assimp/tinygltf): a shipped product ships baked assets",
    "ya-resource-ktx": "load-time KTX2/Basis transcoder (libktx): the offline asset path replaces it",
}

# Bumped when the surface below changes, so a cache written under the old model cannot answer for the
# new one.
SURFACE = "wasm-capability-3"

# The baseline that shipped before the fingerprint recorded a mode. Its counts came from a debug
# configure; naming it here is what turns "this release run disagrees with the baseline" into
# "the two were measured in different modes", which is a 口径 mismatch and not a code finding.
# New baselines record their own mode, so this default only covers files written before that.
BASELINE_MODE = "debug"

# Include roots a wasm build does not have, matched case-insensitively against the root path: the
# Vulkan SDK / vulkan-headers / VMA, asio's OS socket layer, desktop GL/glad, libktx (the load-time
# KTX2 transcoder, which the offline asset path replaces) and spirv-cross (host shader reflection, for
# the same reason slang stays on the host).
HOST_ONLY_ROOTS = ("vulkan", "asio", "glad", "ktx", "spirv-cross", "backend/vulkan")

# Defines that are a *verdict about the platform*, not a feature request: a wasm build has neither
# backend compiled in.
# One backend define only: YA_HAVE_GL_BACKEND is deliberately NOT here, because the merged GL
# backend compiles into the wasm product (its own 3-TU object tree plus the linked archive).
HOST_ONLY_DEFINES = ("YA_HAVE_VULKAN_BACKEND",)

# The compile database is a snapshot of one configure. Two things make it stale without ever looking
# broken: a build script that started emitting a define (or a target) after it was generated, and a
# generator run that happened before an option existed. Both read as "N translation units broke" when
# they are read as a compile result, which is the one thing this probe must not do.
#
# The mtime half catches the general case: any build input newer than the database means the database
# predates a configure decision. The define half names the specific decision, because "missing
# -DYA_SHARED from ya_linkage" is actionable and "80 TUs failed" is not.
#
# A compile database is a function of these inputs: every build script (the root drivers, the per-module
# xmake.lua files, Test.xmake.lua) and the configure xmake remembers in .xmake/<plat>/<arch>/xmake.conf.
# The glob list that used to live here covered only the root drivers, so a per-module xmake.lua that added
# a source left the database silently describing the old target -- the "gate that lies" failure this whole
# check exists to prevent, in the other direction.
BUILD_SCRIPT_NAMES = ("xmake.lua",)
BUILD_SCRIPT_SUFFIXES = (".xmake.lua",)
PRUNED_DIRECTORIES = {"build", "build_cache", ".git", ".xmake", "__pycache__", "Saved", "Package",
                      "LearnOpenGL", "Vulkan-Samples-Assets"}

# Defines xmake emits into every compile command unconditionally (value 0 or 1), so a database
# without them cannot describe a configure this tree can produce.
REQUIRED_DEFINES = {"YA_SHARED": "ya_linkage"}

UNITY_INCLUDE = re.compile(r'^#include\s+"([^"]+)"', re.MULTILINE)
OBJECT_TARGET = re.compile(r"[/]\.objs/([^/]+)/")
# xmake names the platform, arch and build mode inside the object path it writes:
#   build/.objs/<target>/<plat>/<arch>/<mode>/<source>.o
# That is the one place a compile database says which configure produced it.
OBJECT_PLATFORM = re.compile(r"[/]\.objs/[^/]+/([^/]+)/([^/]+)/([^/]+)/")
TARGET_TRIPLE = re.compile(r"(?:^|\s)-target\s+(\S+)")
EMSCRIPTEN_COMPILER = re.compile(r"(?:^|/)(?:em\+\+|emcc)$")

# A database from one of these is a host build; anything else (wasm above all) is not a measurement this
# gate can make.
HOST_PLATFORMS = ("macosx", "linux", "windows")

# Thread primitives a wasm link cannot honour. Emscripten without pthreads has no working thread constructor:
# it does not degrade, it aborts at run time ("thread constructor failed", system_error 138 -- measured on the
# ya-runtime link). Compiling one therefore proves nothing, which is why this check reads sources instead of
# results: the sweep would happily report such a TU as a pass.
#
# What is flagged is *creating* a thread -- std::thread/std::jthread/std::async -- not observing one:
# std::thread::id, std::this_thread::get_id() and std::thread::hardware_concurrency() create nothing and are
# legal on every platform, so the pattern excludes std::thread::<member> on purpose.
THREAD_CREATION = (
    ("std::thread", re.compile(r"\bstd::thread\b(?!\s*::)")),
    ("std::jthread", re.compile(r"\bstd::jthread\b")),
    ("std::async", re.compile(r"\bstd::async\b")),
)
# Cheap pre-filter: a TU that never names one of these cannot create a thread. Including condition_variable
# keeps the candidate set honest for a later rule without preprocessing every TU in the sweep.
THREAD_MENTION = re.compile(r"\bstd::(?:thread|jthread|async)\b|\bcondition_variable\b")
PREPROCESSOR_MARKER = re.compile(r'^#\s+(\d+)\s+"(.*)"')

# Submodules are not the engine's build files: the parent repo cannot gate them (Engine/Plugins/* is a
# gitlink, and changing one means forking the dependency). A hit there is reported -- so a new one shows up in
# the log -- but it cannot turn this gate red, because the fix is not in this tree. The one that exists today
# is log.cc's optional AsyncLogger/AsyncLogControl: the engine only ever constructs logcc::SyncLogger
# (Core/Log.cpp), and nothing calls AsyncLogControl::run(), so no thread is created on any platform.
FOREIGN_SOURCES = ("Engine/Plugins/",)

# TUs that exist only in one threading model. Which one a target compiles is the build's decision
# (Engine/Source/Framework/Core/xmake.lua picks TaskQueue.Multithreaded.cpp or TaskQueue.SingleThreaded.cpp
# through ya_has_multithreading()), and a compile database cannot say it: it lists the build that produced it,
# which here is the host one. A wasm build is single-threaded by definition, so its pool implementation is not
# part of it -- auditing the pool would report a leak into a build that never compiles it. The single-threaded
# implementation is audited like everything else, and it is the one a wasm build does compile.
MODEL_BOUND_FILES = ("Core/Async/TaskQueue.Multithreaded.cpp",)


def toolchain(call):
    """Run one build-package toolchain query; an unusable toolchain ends this probe with why.

    The probe's contract is a command: it either measures or it says what is missing. The package
    raises, so the message is what turns back into the exit status here.
    """
    try:
        return call()
    except wasm.ToolchainError as error:
        sys.exit(str(error))


def emscripten_version(emxx: Path, env: dict[str, str]) -> tuple[str | None, str]:
    """The first line of --version names the toolchain; counts are only comparable within one.

    Returns (version, diagnostic). The version is None when it cannot be read, and the diagnostic says
    why. A failed probe is not a version: treating it as one turned "em++ cannot run" into "the
    baseline was recorded with a different toolchain", which blames the data for a broken environment.
    """
    result = launch.probe([str(emxx), "--version"], capture_output=True, text=True, env=env)
    text = (result.stdout or "") + (result.stderr or "")
    first_line = text.strip().splitlines()[0].strip() if text.strip() else ""
    if result.returncode != 0:
        detail = first_line or "(no output)"
        return None, "em++ --version exited " + str(result.returncode) + ": " + detail
    for token in first_line.split():
        if token[:1].isdigit():
            return token, ""
    detail = first_line or "(no output)"
    return None, "em++ --version reported no version in its first line: " + detail


def is_engine_local(path: str) -> bool:
    """A path this checkout owns. Third-party packages and the emscripten sysroot do not count."""
    normalized = path.replace("\\", "/")
    root       = REPO.as_posix().rstrip("/") + "/"
    if os.name == "nt":
        return normalized.lower().startswith(root.lower())
    return normalized.startswith(root)


def is_host_only_root(root: str) -> bool:
    lowered = root.replace("\\", "/").lower()
    return any(marker in lowered for marker in HOST_ONLY_ROOTS)


def entry_tokens(entry: dict) -> list[str]:
    """One compile entry as argv.

    Shlex is the right reader for the POSIX `command` string, but its escape rules eat the
    separators in `C:\\dir\\file`: xmake writes an `arguments` list on Windows precisely
    because there is no shell to re-split it, so that list is used verbatim there.
    """
    arguments = entry.get("arguments")
    if isinstance(arguments, list):
        return [str(argument) for argument in arguments]
    tokens = shlex.split(entry.get("command") or "", posix=(os.name != "nt"))
    # posix=False keeps the quotes around a path with spaces; they are shell syntax, not part
    # of the path the compiler receives.
    return [token[1:-1] if len(token) >= 2 and token[0] == token[-1] == '"' else token
            for token in tokens]


def parse_flags(tokens: list[str]) -> tuple[list[str], list[str]]:
    """Include roots and defines out of one host compile command.

    -I comes in two shapes: glued (-IEngine/...) and separate (-I ${workspace_root}/...). Reading only the glued
    shape silently dropped every package root, which reads as "package X is not available" when it
    only meant "the flag parser ignored it". MSVC spells the same two flags /I and /D; a Windows host
    database is the one this probe is measured from there, so both spellings are parsed.
    """
    roots: list[str] = []
    defines: list[str] = []
    index = 0
    while index < len(tokens):
        token = tokens[index]
        if token in ("-I", "-isystem", "-iquote") or (os.name == "nt" and token == "/I"):
            if index + 1 < len(tokens):
                roots.append(tokens[index + 1])
            index += 2
            continue
        if token.startswith("-I") and len(token) > 2:
            roots.append(token[2:])
        elif os.name == "nt" and token.startswith("/I") and len(token) > 2:
            roots.append(token[2:])
        elif token.startswith("-D"):
            defines.append(token[2:])
        elif os.name == "nt" and token.startswith("/D") and len(token) > 2:
            defines.append(token[2:])
        index += 1
    return roots, defines


def entry_command(entry: dict) -> str:
    return " ".join(entry_tokens(entry))


def entry_target(entry: dict) -> str | None:
    """The xmake target a compile entry belongs to, from the -o path xmake wrote."""
    # MSVC writes /Fo paths with backslashes; the record is still the same layout.
    match = OBJECT_TARGET.search(entry_command(entry).replace("\\", "/"))
    return match.group(1) if match else None


def unity_sources(unity: Path) -> list[Path]:
    """The sources a generated unity file includes -- xmake writes them as quoted relative paths."""
    try:
        text = unity.read_text(errors="ignore")
    except OSError:
        return []
    return [(unity.parent / name).resolve() for name in UNITY_INCLUDE.findall(text)]


def entry_sources(entry: dict) -> list[Path]:
    """Every source a compile entry builds: itself, or the list inside a unity file."""
    path = Path(entry.get("file", ""))
    if not path.is_absolute():
        path = (Path(entry.get("directory") or REPO) / path)
    path = path.resolve()
    if "/.gens/" in path.as_posix():
        return unity_sources(path)
    return [path]


def declared_targets(module_dir: Path) -> list[str]:
    """xmake target names declared under the module directory, in declaration order."""
    names: list[str] = []
    for script in sorted(module_dir.rglob("xmake.lua")):
        try:
            text = script.read_text(errors="ignore")
        except OSError:
            continue
        for match in re.finditer(r'target\(\s*["\']([^"\']+)["\']\s*\)', text):
            if match.group(1) not in names:
                names.append(match.group(1))
    return names


def target_module_map() -> dict[str, str]:
    """target name -> module, for the targets the seven CPU modules declare."""
    owners: dict[str, str] = {}
    for module in CPU_MODULES:
        for target in declared_targets(REPO / "Engine/Source/Framework" / module):
            owners.setdefault(target, module)
    return owners


def load_database(path: Path) -> list[dict]:
    if not path.exists():
        sys.exit(
            f"{display(path)} is missing: the wasm gate reads the host flags from it.\n"
            "  run ./ya cfg (or xmake project -k compile_commands) in this checkout first."
        )
    try:
        return json.loads(path.read_text())
    except ValueError as error:
        sys.exit(f"{display(path)} is not valid JSON ({error}): regenerate it with "
                 f"xmake project -k compile_commands")


def database_identity(entries: list[dict]) -> dict:
    """Which configure produced the database, read from xmake's own object paths and compiler.

    A compile database says nothing about the platform in a field; it says it everywhere in the command.
    .objs/<target>/<plat>/<arch>/<mode>/ is xmake's layout, the -target triple is clang's, and the
    compiler is named em++/emcc when the configure was wasm.
    """
    configures: dict[tuple[str, str, str], int] = {}
    triples: set[str] = set()
    wasm_compiler = 0
    for entry in entries:
        command = entry_command(entry)
        # MSVC spells its /Fo path with backslashes; xmake's layout is unchanged.
        normalized = command.replace("\\", "/")
        match = OBJECT_PLATFORM.search(normalized)
        if match:
            configures[match.groups()] = configures.get(match.groups(), 0) + 1
        triple = TARGET_TRIPLE.search(normalized)
        if triple:
            triples.add(triple.group(1))
        head = normalized.strip().split(" ", 1)[0] if normalized.strip() else ""
        if EMSCRIPTEN_COMPILER.search(head):
            wasm_compiler += 1
    return {
        "configures": sorted(configures.items(), key=lambda item: -item[1]),
        "triples": sorted(triples),
        "wasm_compiler_entries": wasm_compiler,
        "entries": len(entries),
    }


def describe_database(identity: dict) -> str:
    configures = identity["configures"]
    if not configures:
        return "unknown configure"
    (plot, arch, mode), _ = configures[0]
    text = f"{plot}/{arch}/{mode}"
    if len(configures) > 1:
        text += f" (+{len(configures) - 1} other)"
    return text


def database_refusal(identity: dict, database: Path) -> list[str] | None:
    """Why this database cannot be measured, or None when it is a host build."""
    platforms = {plot for (plot, _, _), _ in identity["configures"]}
    wasm = ("wasm" in platforms
            or identity["wasm_compiler_entries"] > 0
            or any("wasm" in triple for triple in identity["triples"]))
    if not wasm and len(platforms) == 1 and platforms <= set(HOST_PLATFORMS):
        return None

    lines = [f"the compile database is not from a host configure: {display(database)}",
             f"  configure: {describe_database(identity)}"]
    if wasm:
        lines += [
            "  a wasm configure legitimately omits host-only targets -- RHI/Shader/* (the SPIR-V front",
            "  end) is not compiled there -- so measuring it would report that absence as \"the measured",
            "  set shrank\", and --update-baseline would write wasm numbers into the baseline every host",
            "  run is compared against.",
        ]
    elif not platforms:
        lines += [
            "  no entry names a platform; this probe only trusts a database it can identify, because an",
            "  unidentified one can silently describe a different configure.",
        ]
    elif len(platforms) > 1:
        lines += [f"  the database mixes platforms ({', '.join(sorted(platforms))}); it is not one "
                  f"configure's record."]
    else:
        lines += [f"  {', '.join(sorted(platforms))} is not a host platform this gate measures "
                  f"(host: {', '.join(HOST_PLATFORMS)})."]
    lines += [
        "  regenerate the host database, then re-run:",
        "    xmake f -c -p macosx -a arm64 -y && xmake project -k compile_commands    (or ./ya cfg)",
        "  the baseline is not touched by this run; never run --update-baseline against this database.",
    ]
    return lines


def database_defines(entries: list[dict]) -> dict[str, set[str]]:
    """Every -D name in the database, with the values it was seen with (define -> {value, ...}).

    A name is FOO for both -DFOO and -DFOO=1; the value set keeps 0 and 1 apart without pretending one
    database entry is more authoritative than another.
    """
    defines: dict[str, set[str]] = {}
    for entry in entries:
        _, flags = parse_flags(entry_tokens(entry))
        for flag in flags:
            name, _, value = flag.partition("=")
            if name:
                defines.setdefault(name, set()).add(value)
    return defines


def build_inputs(repo: Path = REPO) -> list[Path]:
    """Every file whose change can invalidate a compile database: build scripts plus the configure.

    Walked with pruning rather than a recursive glob: the two asset submodules under Engine/ThirdParty are
    the bulk of the tree and contain no build scripts, and this runs on every gate invocation. Measured at
    29 ms for 76 inputs on a warm cache.
    """
    inputs: list[Path] = []
    for root, directories, files in os.walk(repo):
        directories[:] = [name for name in directories
                          if name not in PRUNED_DIRECTORIES and not name.startswith("build")]
        for name in files:
            if name in BUILD_SCRIPT_NAMES or name.endswith(BUILD_SCRIPT_SUFFIXES):
                inputs.append(Path(root) / name)
    # The configure record: the same sources compile with different flags after a mode/option change, and
    # the database on disk still carries the old ones.
    inputs.extend(sorted((repo / ".xmake").glob("*/*/xmake.conf")))
    return sorted(set(inputs))


def database_staleness(entries: list[dict], database: Path, repo: Path = REPO) -> list[str]:
    """Why this database no longer describes the current configure, or an empty list.

    Deliberately *not* a measurement problem: a stale database has to be refused, because every TU that
    lost a define it needs fails to compile, and the resulting "N translation units broke" is a false
    claim about the code. The fix is one command, so say which command.
    """
    defines = database_defines(entries)
    missing = [(name, option) for name, option in REQUIRED_DEFINES.items() if name not in defines]
    lines: list[str] = []
    for name, option in missing:
        lines.append(f"{display(database)} is stale (missing -D{name} from {option}); run: "
                     "xmake project -k compile_commands")

    try:
        database_time = database.stat().st_mtime
    except OSError:
        return lines
    newer: list[tuple[float, Path]] = []
    for script in build_inputs(repo):
        try:
            script_time = script.stat().st_mtime
        except OSError:
            continue
        if script_time > database_time:
            newer.append((script_time, script))
    if newer:
        # The newest input is the useful example: it is the edit that made the database stale, and the
        # count says whether this is one file or a rebase that moved the whole build graph.
        moved_time, moved = max(newer, key=lambda item: item[0])
        age = max(0, int(time.time() - moved_time))
        lines.append(
            f"{display(database)} is older than {display(moved)} "
            f"({len(newer)} build input(s) moved since it was generated, newest {age}s ago); "
            "run: xmake project -k compile_commands")
    return lines


def refresh_database(database: Path, repo: Path = REPO) -> None:
    """Regenerate the compile database in place (`--refresh`)."""
    generated = repo / "compile_commands.json"
    if database.resolve() != generated.resolve():
        sys.exit(f"--refresh regenerates {display(generated)}; it cannot regenerate {display(database)}."
                 " Point --database at the generated file, or drop --refresh.")
    print(f"refreshing {display(database)}: xmake project -k compile_commands")
    result = launch.probe(["xmake", "project", "-k", "compile_commands", "-y"], cwd=repo,
                            capture_output=True, text=True)
    if result.returncode != 0:
        detail = (result.stderr or result.stdout).strip()[-2000:]
        sys.exit(f"xmake project -k compile_commands failed ({result.returncode}):" + chr(10) + detail)


def configure_fingerprint(entries: list[dict]) -> dict:
    """The configure facts a count is comparable within, as recorded in the baseline.

    The canaries are the required defines and the values they were seen with. They are repo facts, not
    machine facts, so a baseline recorded on one laptop stays comparable on another; they are also the
    only defines narrow enough to be stable -- every module mirrors its own YA_*_API export macro into
    its targets, so "all YA_* defines" would make adding a target look like a configure change.

    A canary whose value moved (shared 1 -> 0) is a real configure change: monolith and shared builds
    compile different TUs, and the recorded counts describe the old one. A canary
    that is missing is a stale database, refused before this is ever compared.
    """
    defines = database_defines(entries)
    identity = database_identity(entries)
    plat, arch, mode = identity["configures"][0][0] if identity["configures"] else ("", "", "")
    return {
        "defines": {name: sorted(defines[name]) for name in sorted(REQUIRED_DEFINES) if name in defines},
        # The platform/arch/mode the counts were taken in. Not decoration: a mode change moves the
        # compile flags and the unity grouping, so the number of TUs a target owns is a different
        # number in each mode. A comparison has to be same-mode or it is not a comparison.
        "configure": {"plat": plat, "arch": arch, "mode": mode},
    }


def target_flags(entries: list[dict]) -> list[str]:
    """The include roots and defines of one target, resolved and stripped of host-only capability.

    Every entry of a target carries the same flags; the union is only there to make that assumption
    harmless. Resolving relative roots matters because xmake emits target-relative -I roots together
    with the directory the command ran in, and this probe runs every command from the repo root.
    """
    roots: list[str] = []
    defines: dict[str, str] = {}
    for entry in entries:
        entry_roots, entry_defines = parse_flags(entry_tokens(entry))
        directory = Path(entry.get("directory") or REPO)
        for root in entry_roots:
            absolute = Path(root)
            if not absolute.is_absolute():
                absolute = (directory / root).resolve()
            text = str(absolute)
            if is_host_only_root(text) or text in roots:
                continue
            roots.append(text)
        for define in entry_defines:
            key = define.split("=", 1)[0]
            if key in HOST_ONLY_DEFINES or key in defines:
                continue
            defines[key] = define
    return [f"-I{root}" for root in roots] + [f"-D{define}" for define in defines.values()]


def discover(entries_in: list[dict], modules: list[str],
             include_held_out: bool) -> tuple[list[dict], dict[str, str]]:
    """One row per swept target: its flags, and the TUs of its own module that it compiles."""
    declared = target_module_map()
    sources: dict[str, set[Path]] = {}
    entries: dict[str, list[dict]] = {}
    for entry in entries_in:
        target = entry_target(entry)
        if target is None:
            continue
        entries.setdefault(target, []).append(entry)
        sources.setdefault(target, set()).update(entry_sources(entry))

    rows: list[dict] = []
    for target in sorted(entries):
        module = declared.get(target)
        if module is None or module not in modules:
            continue
        held_out = target in HELD_OUT_TARGETS
        if held_out and not include_held_out:
            continue
        prefix = f"Engine/Source/Framework/{module}/"
        tus: list[str] = []
        for path in sources[target]:
            try:
                relative = path.relative_to(REPO).as_posix()
            except ValueError:
                continue
            if relative.startswith(prefix) and relative not in tus:
                tus.append(relative)
        if not tus:
            continue
        rows.append({
            "target": target,
            "module": module,
            "order": (CPU_MODULES.index(module), target),
            "flags": target_flags(entries[target]),
            "tus": sorted(tus),
            "held_out": held_out,
            "failures": [],
        })
    rows.sort(key=lambda row: row["order"])
    return rows, dict(HELD_OUT_TARGETS)


def depfile_dependencies(text: str) -> list[str] | None:
    """The dependency spellings in a depfile, with the target's drive letter intact."""
    text = text.replace("\\\r\n", " ").replace("\\\n", " ")
    # The target separator is a colon followed by whitespace. A Windows drive letter has a
    # backslash after its colon, so it cannot be mistaken for the separator.
    separator = re.search(r":\s+", text)
    if separator is None:
        return None
    deps = text[separator.end():]
    entries: list[str] = []
    current = ""
    escaped = False
    for char in deps:
        if escaped:
            # Make syntax escapes whitespace, `#`, `:`, and `\`. A Windows path's separator is a
            # bare backslash followed by another path character, which is data, not an escape.
            if char in " \t#:\\":
                current += char
            else:
                current += "\\" + char
            escaped = False
        elif char == "\\":
            escaped = True
        elif char.isspace():
            if current:
                entries.append(current)
                current = ""
        else:
            current += char
    if current:
        entries.append(current)
    return entries


def read_depfile(path: Path) -> list[list] | None:
    """Absolute dependency paths with their stat, from the depfile em++ wrote (-MMD -MF)."""
    try:
        text = path.read_text()
    except OSError:
        return None
    entries = depfile_dependencies(text)
    if entries is None:
        return None
    collected = []
    for entry in entries:
        # The source itself is written relative to the compile's cwd, the rest comes from -I roots.
        path = Path(entry)
        if not path.is_absolute():
            path = REPO / entry
        text = path.as_posix()
        # Only this checkout's files are worth statting: a package or emscripten sysroot header is
        # pinned by the -I path / toolchain version already in the cache key, and they are the bulk of
        # a dependency list (glm alone pulls several hundred per TU).
        if not is_engine_local(text):
            continue
        try:
            stat = os.stat(text)
        except OSError:
            continue
        collected.append([text, stat.st_mtime_ns, stat.st_size])
    return collected


def read_errors(stderr: str) -> list[str]:
    lines = [line.strip() for line in stderr.splitlines()]
    errors = [line for line in lines
              if ": error:" in line or "fatal error:" in line or " error: " in line]
    return (errors or lines[-2:])[:2]


def source_stamp() -> str:
    """Stat stamp over every engine source and header the surface can see.

    A failed TU writes no depfile, so its cache entry cannot be validated against the files it did not
    get to read. This stamp is coarser on purpose: any engine source edit re-tries the known failures,
    which is a handful of TUs.
    """
    digest = hashlib.sha256()
    for pattern in (
        "Engine/Source/Framework/**/*.h",
        "Engine/Source/Framework/**/*.cpp",
        "Engine/Plugins/**/*.h",
        "Engine/Shader/Slang/Generated/**/*.h",
    ):
        for path in sorted(REPO.glob(pattern)):
            try:
                stat = path.stat()
            except OSError:
                continue
            digest.update(f"{path.relative_to(REPO)}|{stat.st_mtime_ns}|{stat.st_size}\n".encode())
    return digest.hexdigest()


def cache_key(target: str, relpath: str, flags: list[str], emid: str) -> str:
    """Keyed by the target's own flags, so a new target adds rows instead of invalidating the tree."""
    digest = hashlib.sha256()
    for part in (SURFACE, emid, target, relpath, "\0".join(sorted(flags))):
        digest.update(part.encode())
        digest.update(b"\0")
    return digest.hexdigest()


def cache_fresh(entry: dict, stamp: str) -> bool:
    if "tu" not in entry:
        return False  # an entry that does not name its own TU cannot notice that TU being edited
    deps = entry.get("deps")
    if deps is None:
        return entry.get("stamp") == stamp
    for path, mtime, size in deps:
        if not is_engine_local(path):
            continue  # pinned by the -I path or the toolchain version in the key
        try:
            stat = os.stat(path)
        except OSError:
            return False
        if stat.st_mtime_ns != mtime or stat.st_size != size:
            return False
    return True


def compile_tu(relpath: str, emxx: Path, flags: list[str], env: dict[str, str],
               depdir: Path) -> tuple[bool, list[str], list | None]:
    depfile = depdir / (hashlib.sha1(relpath.encode()).hexdigest() + ".d")
    depfile.unlink(missing_ok=True)
    result = launch.probe(
        [str(emxx), "-c", relpath, *flags, "-std=c++20", "-w", "-MMD", "-MF", str(depfile),
         "-o", os.devnull],
        capture_output=True, text=True, cwd=REPO, env=env)
    ok = result.returncode == 0
    deps = read_depfile(depfile) if ok else None
    if deps is not None:
        # The TU is the one file whose edit must always invalidate the verdict; a depfile that omits it
        # (relative path, unusual -MF layout) would leave a stale pass behind.
        source = (REPO / relpath).as_posix()
        if not any(dep[0] == source for dep in deps):
            stat = os.stat(source)
            deps.append([source, stat.st_mtime_ns, stat.st_size])
    return ok, read_errors(result.stderr), deps


def sweep(rows: list[dict], emxx: Path, env: dict[str, str], jobs: int, emid: str,
          cache: dict[str, dict], stamp: str, use_cache: bool) -> int:
    """Compile every cached-miss TU across all rows in one pool; return the cache hit count."""
    hits = 0
    results: dict[tuple[str, str], tuple[bool, list[str]]] = {}
    pending: list[tuple[str, str, str, list[str]]] = []
    for row in rows:
        for relpath in row["tus"]:
            key = cache_key(row["target"], relpath, row["flags"], emid)
            entry = cache.get(key) if use_cache else None
            if entry is not None and cache_fresh(entry, stamp):
                results[(row["target"], relpath)] = (entry["ok"], entry["errors"])
                hits += 1
            else:
                pending.append((row["target"], relpath, key, row["flags"]))

    def work(item: tuple[str, str, str, list[str]]) -> tuple[str, str, str, bool, list[str], list | None]:
        target, relpath, key, flags = item
        ok, errors, deps = compile_tu(relpath, emxx, flags, env, depdir)
        return target, relpath, key, ok, errors, deps

    with tempfile.TemporaryDirectory(prefix="ya-wasm-probe-") as temporary:
        depdir = Path(temporary)
        if pending:
            with ThreadPoolExecutor(max_workers=max(1, jobs)) as pool:
                for target, relpath, key, ok, errors, deps in pool.map(work, pending):
                    results[(target, relpath)] = (ok, errors)
                    cache[key] = {"tu": relpath, "ok": ok, "errors": errors, "deps": deps,
                                  "stamp": stamp if deps is None else None}

    for row in rows:
        failures = []
        for relpath in row["tus"]:
            ok, errors = results.get((row["target"], relpath), (True, []))
            if not ok:
                failures.append((relpath, errors))
        row["failures"] = sorted(failures)
    return hits


def load_cache() -> dict[str, dict]:
    try:
        raw = json.loads(CACHE_FILE.read_text())
    except (OSError, ValueError):
        return {}
    if raw.get("__surface__") != SURFACE:
        return {}
    for entry in raw.values():
        # Drop the package and sysroot dependencies older entries recorded, so the file shrinks to the
        # engine-local set on the next save without recompiling anything.
        if isinstance(entry, dict) and entry.get("deps") is not None:
            entry["deps"] = [dep for dep in entry["deps"] if is_engine_local(dep[0])]
    return raw


def save_cache(cache: dict[str, dict], emid: str) -> None:
    cache["__surface__"] = SURFACE
    cache["__emscripten__"] = emid
    try:
        CACHE_FILE.parent.mkdir(parents=True, exist_ok=True)
        temporary = CACHE_FILE.with_suffix(".tmp")
        temporary.write_text(json.dumps(cache))
        temporary.replace(CACHE_FILE)
    except OSError:
        pass  # a cache is an optimisation; an unwritable build/ must not fail the gate


def load_baseline(path: Path) -> dict | None:
    try:
        return json.loads(path.read_text())
    except (OSError, ValueError):
        return None


def display(path: Path) -> str:
    """Repo-relative when the path is inside the checkout; absolute otherwise."""
    try:
        return path.resolve().relative_to(REPO).as_posix()
    except ValueError:
        return path.as_posix()


def write_baseline(path: Path, rows: list[dict], emid: str, fingerprint: dict) -> None:
    targets = {}
    for row in rows:
        if row["held_out"]:
            continue
        failures = row["failures"]
        targets[row["target"]] = {
            "module": row["module"],
            "translation_units": len(row["tus"]),
            "compiles": len(row["tus"]) - len(failures),
            "known_failures": [{"tu": tu, "error": errors[0] if errors else ""}
                               for tu, errors in failures],
        }
    baseline = {
        "surface": SURFACE,
        "emscripten": emid,
        "date": datetime.date.today().isoformat(),
        "command": "uv run --python 3.12 python Engine/Test/Integration/wasm/compile_probe.py "
                   "--all-cpu --update-baseline",
        "how_to_update": "Run the command above deliberately, review the diff of this file, and commit "
                         "it with the change that moved the numbers. The gate never writes this file. "
                         "A row that changes module or loses TUs usually means a target was split or "
                         "the module's build files moved sources between targets.",
        "config": fingerprint,
        "how_to_compare": "config is the configure these counts were recorded under (its canary defines). "
                          "A run whose configure differs is refused instead of compared: regenerate the "
                          "database and the baseline together when the configure itself moves.",
        "held_out_targets": {target: reason for target, reason in HELD_OUT_TARGETS.items()},
        "targets": targets,
    }
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(baseline, indent=2) + "\n")


def project_text(relpath: str, flags: list[str], emxx: Path,
                env: dict[str, str]) -> tuple[list[tuple[str, int, str]], str | None]:
    """The preprocessed TU, restricted to lines that come from this repository.

    Two reasons it is the preprocessed form and not the file's text:
      * `#if !defined(__EMSCRIPTEN__)` regions are not compiled into this platform, so a mention there is not
        a defect -- flagging it would push code to restate the platform instead of gating it;
      * project *headers* the TU includes are part of the TU, so a thread owned by one of them is caught too.
    System headers are skipped by their path: libc++ mentions threads everywhere and none of it is ours.

    Returns (lines, error); lines carry their real file and line so the report names the source, not the
    preprocessed offset.
    """
    # The audit asks what a *wasm* build of this TU compiles, and the database it reads is the host one the
    # sweep is measured from. On wasm the model is single-threaded by definition (xmake/Modules.lua: wasm is
    # never multi-threaded), so state that instead of inheriting the host's answer -- otherwise every
    # `#if YA_THREADING_MULTITHREADED` declaration would be audited as the desktop build and read as a leak.
    wasm_flags = [flag for flag in flags if not flag.startswith("/DYA_SHARED")
                  and not flag.startswith("-DYA_SHARED")]
    result = launch.probe(
        [str(emxx), "-E", relpath, *wasm_flags, "-DYA_SHARED=0", "-std=c++20", "-w"],
        capture_output=True, text=True, cwd=REPO, env=env)
    if result.returncode != 0:
        lines = result.stderr.strip().splitlines() or ["preprocessing failed"]
        return [], next((line for line in lines if "error:" in line), lines[0])

    build_root = str(REPO / "build")
    lines: list[tuple[str, int, str]] = []
    current, number = "", 0
    for line in result.stdout.splitlines():
        marker = PREPROCESSOR_MARKER.match(line)
        if marker:
            number = int(marker.group(1))
            # The marker echoes the path the compiler was handed, so the TU itself arrives relative
            # ("Engine/Source/...") while its headers arrive as absolute -I paths. Resolve both, or the
            # file under audit is the one file the audit never reads.
            current = str((REPO / marker.group(2)).resolve())
            continue
        if current and current.startswith(str(REPO)) and not current.startswith(build_root):
            lines.append((current, number, line))
        number += 1
    return lines, None


def audit_thread_primitives(rows: list[dict], emxx: Path, env: dict[str, str],
                            jobs: int) -> list[str]:
    """Every swept TU that would *create* a thread on wasm, as "target: file:line (primitive)".

    The threading model (Core/Async/Multithreading.h) keeps the task system's threads out of a single-threaded
    build by construction. Nothing keeps the *next* std::thread out, and the sweep cannot: such a TU compiles
    against Emscripten's stubs and only fails at run time. This is that check, and it is deliberately the same
    class of finding as the rest of this gate -- a host capability compiled into the platform.
    """
    candidates: list[tuple[str, str, list[str]]] = []
    for row in rows:
        failed = {relpath for relpath, _errors in row["failures"]}
        for relpath in row["tus"]:
            if relpath in failed:
                continue
            if any(relpath.endswith(name) for name in MODEL_BOUND_FILES):
                continue
            try:
                text = (REPO / relpath).read_text(errors="ignore")
            except OSError:
                continue
            if THREAD_MENTION.search(text):
                candidates.append((row["target"], relpath, row["flags"]))

    def audit_one(candidate: tuple[str, str, list[str]]) -> list[str]:
        target, relpath, flags = candidate
        lines, error = project_text(relpath, flags, emxx, env)
        if error is not None:
            return [f"{target}: {relpath}: could not preprocess ({error})"]
        findings: list[str] = []
        for file, number, text in lines:
            for name, pattern in THREAD_CREATION:
                if pattern.search(text):
                    try:
                        shown = Path(file).resolve().relative_to(REPO).as_posix()
                    except ValueError:
                        shown = file
                    findings.append(f"{target}: {shown}:{number}: {name}")
        return findings

    found: list[str] = []
    with ThreadPoolExecutor(max_workers=max(1, jobs)) as pool:
        for result in pool.map(audit_one, candidates):
            found.extend(result)
    return found


def split_foreign(hits: list[str]) -> tuple[list[str], list[str]]:
    """Findings in this repository vs findings in a submodule (reported, never fatal)."""
    ours, foreign = [], []
    for hit in hits:
        path = hit.split(": ", 1)[-1].split(":", 1)[0]
        (foreign if any(path.startswith(prefix) for prefix in FOREIGN_SOURCES) else ours).append(hit)
    return ours, foreign


def compare(rows: list[dict], baseline: dict, emid: str, fingerprint: dict
            ) -> tuple[list[str], list[str], list[str]]:
    """(regressions, stale notes, refusals). A regression names the target, both counts and the failing TU.

    The third list is the 口径 check: counts only compare inside ONE mode. A release database against a
    debug baseline produces rows that look deleted or shrunken for a reason no source caused, so the
    honest answer is "these two were not measured the same way", not a list of per-target findings.
    """
    problems: list[str] = []
    stale: list[str] = []
    blocked: list[str] = []

    recorded_config = baseline.get("config") or {}
    recorded_configure = recorded_config.get("configure") or {}
    recorded_mode = recorded_configure.get("mode") or BASELINE_MODE
    current_mode = (fingerprint.get("configure") or {}).get("mode") or ""
    if current_mode and current_mode != recorded_mode:
        recorded_shown = recorded_configure or (
            "no configure recorded (pre-mode baseline, counted in " + BASELINE_MODE + ")")
        blocked.append("  recorded: " + str(recorded_shown))
        blocked.append("  this run: " + str(fingerprint.get("configure")))
        blocked.append("  compare like with like, do not re-record to make this green:")
        blocked.append("    ./ya cfg --mode " + recorded_mode + "   # then re-run this gate")
        return problems, stale, blocked
    previous = baseline.get("targets", {})
    current = {row["target"]: row for row in rows if not row["held_out"]}

    if baseline.get("surface") != SURFACE:
        problems.append(f"baseline was recorded under surface {baseline.get('surface')!r}, this run "
                        f"measures {SURFACE!r}: regenerate it deliberately")
    if baseline.get("emscripten") != emid:
        problems.append(f"baseline was recorded with emscripten {baseline.get('emscripten')}, this run "
                        f"used {emid}: counts are only comparable within one toolchain")
    recorded_config = baseline.get("config")
    if recorded_config != fingerprint:
        recorded_defines = (recorded_config or {}).get("defines", {})
        current_defines = fingerprint.get("defines", {})
        differences = []
        for name in sorted(set(recorded_defines) | set(current_defines)):
            if recorded_defines.get(name) != current_defines.get(name):
                differences.append(f"{name}: {recorded_defines.get(name)} -> {current_defines.get(name)}")
        detail = "; ".join(differences[:4]) if differences else "the baseline records no configure"
        problems.append(f"baseline was recorded under a different configure ({detail}): the counts "
                        f"only compare within one configure, so this is a baseline update, not a "
                        f"regression")
    recorded_held_out = baseline.get("held_out_targets", {})
    if recorded_held_out != dict(HELD_OUT_TARGETS):
        changed = sorted(set(recorded_held_out) ^ set(HELD_OUT_TARGETS))
        problems.append(f"the held-out target set changed ({', '.join(changed)}): which targets a wasm "
                        f"build compiles is part of the surface, so the baseline has to be regenerated "
                        f"deliberately")

    for target in previous:
        if target not in current:
            problems.append(f"{target}: swept before, not swept now")
    for target, row in current.items():
        compiles = len(row["tus"]) - len(row["failures"])
        if target not in previous:
            problems.append(f"{target} ({row['module']}): owns {len(row['tus'])} translation units but "
                            f"has no baseline row; a new target is a deliberate baseline update")
            continue
        recorded = previous[target]
        known = {failure["tu"] for failure in recorded.get("known_failures", [])}
        new_failures = [(tu, errors) for tu, errors in row["failures"] if tu not in known]
        if new_failures:
            tu, errors = new_failures[0]
            detail = errors[0] if errors else "no error line"
            problems.append(
                f"{target} ({row['module']}): {recorded['compiles']} -> {compiles} translation units "
                f"compile ({recorded['translation_units']} in the baseline, {len(row['tus'])} now)\n"
                f"    first failing TU: {tu}\n"
                f"      {detail}")
            continue
        if len(row["tus"]) < recorded["translation_units"]:
            problems.append(
                f"{target}: the measured set shrank, {recorded['translation_units']} -> "
                f"{len(row['tus'])} translation units. Sources moved out of the target or the sweep no "
                f"longer reaches them; both are baseline updates, not silent ones")
            continue
        if compiles > recorded["compiles"] or len(known) > len(row["failures"]):
            stale.append(
                f"{target}: {recorded['compiles']} -> {compiles} translation units compile; the "
                f"baseline is stale (an improvement, not a regression)")
    return problems, stale, blocked


def print_rows(rows: list[dict], verbose: bool) -> None:
    modules: dict[str, list[dict]] = {}
    for row in rows:
        modules.setdefault(row["module"], []).append(row)
    for module in CPU_MODULES:
        module_rows = modules.get(module, [])
        if not module_rows:
            continue
        total = sum(len(row["tus"]) for row in module_rows)
        compiled = sum(len(row["tus"]) - len(row["failures"]) for row in module_rows)
        print(f"  {module:10s} {compiled:3d}/{total:<3d}")
        broken = any(row["failures"] for row in module_rows)
        if verbose or broken:
            for row in module_rows:
                failed = len(row["failures"])
                print(f"    {row['target']:28s} {len(row['tus']) - failed:3d}/{len(row['tus']):<3d}"
                      + ("  (held out)" if row["held_out"] else ""))


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("modules", nargs="*", help="engine modules to sweep (default: Core)")
    parser.add_argument("--all-cpu", action="store_true",
                        help="every pure-CPU module (the gate's set)")
    parser.add_argument("--gate", action="store_true",
                        help="compare the whole CPU set against the checked-in baseline")
    parser.add_argument("--baseline", type=Path, default=BASELINE,
                        help=f"baseline file (default: {display(BASELINE)})")
    parser.add_argument("--database", type=Path, default=REPO / "compile_commands.json",
                        help="compile database to measure (default: compile_commands.json); its platform "
                             "is asserted, so a wasm database is refused instead of measured")
    parser.add_argument("--refresh", action="store_true",
                        help="regenerate compile_commands.json when the one on disk is stale, then measure it (the ci gates cell passes this)")
    parser.add_argument("--update-baseline", action="store_true",
                        help="rewrite the baseline from this run; deliberate, never automatic")
    parser.add_argument("--jobs", type=int, default=min(8, os.cpu_count() or 1),
                        help="parallel em++ invocations (default: min(8, cpu count))")
    parser.add_argument("--no-cache", action="store_true",
                        help="ignore and do not write the result cache")
    parser.add_argument("--list-targets", action="store_true",
                        help="print the swept/held-out targets with their TU counts and exit")
    parser.add_argument("--include-held-out", action="store_true",
                        help="also measure the held-out capability targets, as separate rows")
    args = parser.parse_args()

    if (args.gate or args.update_baseline) and args.modules:
        parser.error("--gate/--update-baseline sweep the whole CPU set; drop the module arguments")
    if args.gate and args.include_held_out:
        parser.error("--gate compares the baseline, which has no row for a held-out target")
    modules = CPU_MODULES if (args.all_cpu or args.gate or args.update_baseline) else (
        args.modules or ["Core"])

    entries_in = load_database(args.database)
    if not entries_in:
        sys.exit(f"{display(args.database)} has no compile entries: regenerate it with "
                 f"xmake project -k compile_commands")

    # A database that predates a configure decision fails every TU that needs the new define, and this
    # probe would report that as N broken translation units. Refresh it when asked, refuse it when not:
    # a stale database is never a measurement.
    staleness = database_staleness(entries_in, args.database)
    if args.refresh and staleness:
        # Say why before the wait: the next thing this process does is xmake's configure, which can take
        # minutes on a loaded machine, and a gate that looks hung gets bypassed.
        for line in staleness:
            print(f"  {line}")
        started_refresh = time.monotonic()
        refresh_database(args.database)
        print(f"  database refreshed in {time.monotonic() - started_refresh:.1f}s "
              f"(xmake's configure, not this gate)")
        entries_in = load_database(args.database)
        staleness = database_staleness(entries_in, args.database)
    if staleness:
        print("wasm gate RED: refusing to measure a stale compile database")
        for line in staleness:
            print(f"  {line}")
        print("  a database older than the configure reports the configure as a compile failure.")
        print("  Regenerate it and re-run, or pass --refresh and this probe does that first.")
        return 2
    identity = database_identity(entries_in)
    fingerprint = configure_fingerprint(entries_in)

    # A database is a record of one configure. Measuring a wasm one does not describe the platform this
    # gate is about -- it describes a different build -- and its only visible symptom is a shrunken set,
    # which reads as a regression and invites a baseline update that would poison every host run after it.
    if args.gate or args.update_baseline:
        refusal = database_refusal(identity, args.database)
        if refusal:
            print("wasm gate RED: refusing to measure this database")
            for line in refusal:
                print(f"  {line}")
            return 1

    rows, held_out = discover(entries_in, modules, args.include_held_out)
    if not rows:
        sys.exit(f"no swept target under {', '.join(modules)} (run --list-targets)")

    if args.list_targets:
        print(f"# database {display(args.database)}: {describe_database(identity)}")
        for row in rows:
            marker = " (held out)" if row["held_out"] else ""
            print(f"{row['module']:10s} {row['target']:28s} {len(row['tus']):3d} TUs{marker}")
        for target, reason in HELD_OUT_TARGETS.items():
            if not args.include_held_out:
                print(f"{'held out':10s} {target:28s}     {reason}")
        return 0

    emsdk = toolchain(wasm.emsdk)
    emxx = toolchain(lambda: wasm.emscripten_tool("em++"))
    # em++ is a python program and Xcode's python3 is 3.9. Resolve the interpreter instead of assuming
    # the one running the probe qualifies: the gate must not depend on the caller's PATH or python.
    interpreter, toolchain_how = toolchain(wasm.toolchain_python)
    env = toolchain(wasm.environment)
    emid, version_problem = emscripten_version(emxx, env)
    if emid is None:
        # The gate certifies a comparison between two runs of one toolchain. If the toolchain cannot
        # be named, there is nothing to compare -- say that, instead of reporting a baseline mismatch
        # that would send the reader looking for a regression in the code.
        print("cannot determine the toolchain version: " + version_problem)
        print("  emscripten: " + display(emxx))
        print("  em++ interpreter: " + str(interpreter) + " (" + toolchain_how + ")")
        if args.gate:
            print("wasm gate CANNOT CERTIFY: the toolchain must be identifiable for a count to mean "
                  "anything")
            return 2
        if args.update_baseline:
            print("refusing to write a baseline for an unknown toolchain")
            return 2
        emid = "unknown"
    started = time.monotonic()

    use_cache = (not args.no_cache) and emid != "unknown"
    cache = load_cache() if use_cache else {}
    cache.setdefault("__emscripten__", emid)
    stamp = source_stamp()
    hits = sweep(rows, emxx, env, args.jobs, emid, cache, stamp, use_cache)
    if use_cache:
        save_cache(cache, emid)

    elapsed = time.monotonic() - started
    total = sum(len(row["tus"]) for row in rows)
    compiled = sum(len(row["tus"]) - len(row["failures"]) for row in rows)
    print_rows(rows, verbose=args.list_targets or args.include_held_out)
    summary = (f"{compiled}/{total} translation units compile for wasm "
               f"(emscripten {emid}, database {describe_database(identity)}, surface {SURFACE}, "
               f"{elapsed:.1f}s, {hits}/{total} from cache)")

    if args.update_baseline:
        write_baseline(args.baseline, rows, emid, fingerprint)
        print(summary)
        print(f"baseline written: {display(args.baseline)} ({datetime.date.today().isoformat()})")
        return 0

    thread_hits = audit_thread_primitives(rows, emxx, env, args.jobs)
    thread_ours, thread_foreign = split_foreign(thread_hits)

    if args.gate:
        baseline = load_baseline(args.baseline)
        print(summary)
        for hit in thread_foreign:
            print(f"  foreign (reported, not fatal): {hit}")
        if thread_ours:
            print("wasm gate RED: a thread this platform cannot create is compiled into it")
            for hit in thread_ours:
                print(f"  {hit}")
            print("  a wasm link has no pthreads: std::thread there aborts at run time, it does not degrade.")
            print("  read the build's answer through Core/Async/Multithreading.h and give the work to the")
            print("  executor the frame drives (see Engine/Source/Framework/Core/Async/TaskQueue*.cpp)")
            return 1
        print("thread primitives: none created by a swept TU in this repository")
        if baseline is None:
            print(f"wasm gate RED: no baseline at {display(args.baseline)}. Writing one is a "
                  f"deliberate act: --all-cpu --update-baseline")
            return 1
        problems, stale, blocked = compare(rows, baseline, emid, fingerprint)
        if blocked:
            print("wasm gate CANNOT CERTIFY: the baseline and this run are different 口径")
            for line in blocked:
                print(f"  {line}")
            print(f"  baseline: {display(args.baseline)} ({baseline.get('date')}, "
                  f"emscripten {baseline.get('emscripten')}, recorded under "
                  f"{(baseline.get('config') or {}).get('configure', {}).get('mode') or BASELINE_MODE})")
            return 2
        if problems:
            print("wasm gate RED")
            for problem in problems:
                print(f"  {problem}")
            print(f"  baseline: {display(args.baseline)} "
                  f"({baseline.get('date')}, emscripten {baseline.get('emscripten')})")
            print("  if these numbers describe the tree on purpose -- and the configure above is the "
                  "host one -- update the baseline deliberately (never automatically):")
            print("    uv run --python 3.12 python Engine/Test/Integration/wasm/compile_probe.py "
                  "--all-cpu --update-baseline")
            return 1
        for note in stale:
            print(f"  stale baseline: {note}")
        if stale:
            print("  the numbers only track reality after: --all-cpu --update-baseline")
        print("wasm gate OK")
        return 0

    if thread_ours or thread_foreign:
        print(f"{len(thread_ours) + len(thread_foreign)} thread primitive(s) a wasm link cannot create:")
        for hit in thread_ours:
            print(f"  {hit}")
        for hit in thread_foreign:
            print(f"  foreign (reported, not fatal): {hit}")
    for row in rows:
        for relpath, errors in row["failures"][:6]:
            print(f"  {row['target']}: {relpath}")
            for error in errors:
                print(f"    {error[:150]}")
        if len(row["failures"]) > 6:
            print(f"  ... and {len(row['failures']) - 6} more in {row['target']}")
    print(summary)
    return 1 if compiled != total else 0


if __name__ == "__main__":
    sys.exit(main())
