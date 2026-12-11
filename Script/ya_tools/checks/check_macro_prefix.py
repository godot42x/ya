#!/usr/bin/env python3
"""Every preprocessor macro this project emits carries a prefix that says who owns it.

Why: a define is a global namespace. HAVE_VULKAN_BACKEND and BUILD_SHARED_REFLECTS_CORE are the kind of
name an unrelated library can also use, and the collision is silent -- whichever header is included first
wins and the loser's branch compiles out without a diagnostic. The project's answer is one prefix per owner:

    YA_*                    the engine (Engine/Source, Engine/Test, Engine/Programs, Example, xmake.lua)
    LOG_CC_* UTILITY_CC_*   Engine/Plugins/log.cc and Engine/Plugins/utility.cc
    REFLECTS_*  YALUA_*     Engine/Plugins/reflects and Engine/Plugins/yalua
    TEST_CC_*               Engine/Plugins/test.cc
    LAZYSTATIC_*            test/LazyStatic (a scratch prototype, not an engine target)

The plugin prefixes are deliberately not YA_: those libraries happen to live in this repository but they are
library-shaped, and a consumer of utility.cc should see utility.cc's name, not ours.

What is checked, and why both halves:

  1. EMISSION -- every add_defines() name in a build file must carry the prefix owned by the directory that
     emits it. A new unprefixed define fails here.
  2. CONSUMPTION -- every #ifdef / #if defined() identifier in our sources must either be allowlisted as a
     platform/system name (NOMINMAX, _WIN32, ...) or be a name some build file actually emits. This is the
     half that catches a rename done on one side only: the emission is prefixed and green, the reader still
     asks for the old name, the branch silently disappears, and nothing fails until a feature is missed at
     runtime.

A macro the sources define themselves (include guards, the YA_REFLECT_* keyword machinery in Core/Base.h) is
not a build define and is not this gate's business: the allowlist names it, so adding one is a visible edit
rather than a silently accepted unknown.
"""

from __future__ import annotations

import re
import subprocess
import sys
from pathlib import Path

from ya_tools.paths import REPO_ROOT  # the one path authority
from ya_tools import launch  # the one place this tooling records a child process

REPO = REPO_ROOT

# Prefix per owner, keyed by the repository-relative directory that owns the emitter. A file is charged to
# the longest key that prefixes it, so Engine/Plugins/utility.cc is consulted before Engine/Plugins, and an
# xmake file under Engine/Source belongs to the engine. A directory with no entry owns nothing of ours and
# its build files are skipped -- that is how Engine/ThirdParty stays out without a pathspec.
OWNER_PREFIXES = {
    "Engine/Source": "YA_",
    "Engine/Test": "YA_",
    "Engine/Programs": "YA_",
    "Engine/Plugins/log.cc": "LOG_CC_",
    "Engine/Plugins/utility.cc": "UTILITY_CC_",
    "Engine/Plugins/test.cc": "TEST_CC_",
    "Engine/Plugins/reflects": "REFLECTS_",
    "Engine/Plugins/yalua": "YALUA_",
    "test": "LAZYSTATIC_",
    "xmake.lua": "YA_",
    "xmake": "YA_",
    "Example": "YA_",
    # The engine-wide include (option defaults, the shared YA_SHARED switch). It is the root of the
    # engine's build defines but sits directly under Engine/, where no directory key reaches it.
    "Engine/YA.xmake.lua": "YA_",
}

# Names the compiler, the platform, a package or the sources themselves provide. Each entry is a claim that
# this name is not ours to prefix, so adding one must be a deliberate, reviewed edit -- not a way to make a
# red run green. The same table serves both halves: a platform macro is neither ours to emit nor ours to
# rename.
ALLOWED_DEFINES = {
    # an export name, not one of ours to rename
    "yaGetModuleApi": "the module bridge's C export name: ModuleManager looks it up by the literal string, so the "
                      "wasm build aliases that exact identifier per module (add_defines('yaGetModuleApi=...')). "
                      "Prefixing the alias would stop it rewriting the symbol the loader asks for, and renaming "
                      "the export itself breaks every existing project module",
    # third-party library's own documented switch, passed through for its headers
    "IMGUI_DEFINE_MATH_OPERATORS": "imgui's own documented switch (ImVec2 operators); renaming it would stop "
                                   "imgui's headers seeing the switch they are documented to read",
    # the windows shared-build export convention shared by the whole tree
    "BUILD_SHARED_": "the microshit rule's dynamic prefix (BUILD_SHARED_<TARGET>=1); readers in log.cc, "
                     "utility.cc and every plugin header use the same spelling, so the rule, not each "
                     "target, owns the prefix",
    # compiler / language / target
    "NDEBUG": "the toolchain's own release switch, set by the build driver",
    "NOMINMAX": "windows.h's min/max suppression; must precede that header",
    "WIN32_LEAN_AND_MEAN": "windows.h's own scope switch",
    "GL_SILENCE_DEPRECATION": "Apple's GL deprecation notice; the OpenGL backend is still built on macOS",
    "_MSC_VER": "MSVC version",
    "_M_X64": "MSVC target",
    "_M_ARM64": "MSVC target",
    "_M_IX86": "MSVC target",
    "_WIN32": "MSVC/MinGW platform",
    "_WIN64": "MSVC platform",
    "_TRUNCATE": "MSVCRT",
    "_mm_pause": "x86 intrinsic (MSVC <intrin.h>)",
    "__APPLE__": "clang target",
    "__i386__": "clang/gcc x86 target",
    "__clang__": "compiler",
    "__GNUC__": "compiler",
    "__EMSCRIPTEN__": "emcc target",
    "__linux__": "target",
    "__aarch64__": "target",
    "__x86_64__": "target",
    "__cplusplus": "language level",
    "__cpp_lib_stacktrace": "the standard library feature-test macro for C++23 <stacktrace>; the library sets it, the build cannot",
    "_OPENMP": "compiler runtime",
    # third-party macros read from inside our own translation units
    "GLM_ENABLE_EXPERIMENTAL": "glm's opt-in; must precede the include (Core/Math/GLM.h)",
    "JPH_ENABLE_ASSERTS": "Jolt's own switch, set from a Jolt build option",
    "JPH_EXTERNAL_PROFILE": "Jolt's own switch",
    "VK_EXT_MESH_SHADER_EXTENSION_NAME": "vulkan-headers' extension name",
    "JPH_PROFILE_ENABLED": "Jolt's own switch",
    "LOG_CC_PROFILE_ENABLE": "log.cc's manual profiling switch, commented out in src/log.h",
    "_LIBCPP_VERSION": "libc++'s own version macro",
    "__top_level_namespace": "log.cc's system-header probe (see src/base.h)",
    "UNUSED": "kernel-style attribute token repeated before a system header",
}

# Two emission shapes in this tree, and missing either one silently exempts a whole directory:
# add_defines("NAME") and target:add("defines", "NAME").
DEFINE_CALL = re.compile(r'add_defines\s*\(|:add\s*\(\s*"defines"')
EMITTED_QUOTED = re.compile(r'"([A-Za-z_][A-Za-z0-9_]*)')
# Three shapes emit in this tree: add_defines("NAME"), target:add("defines", "NAME"), and a
# local ... = "NAME" fed to one of them. Missing the middle one silently exempted log.cc/utility.cc.
DEFINE_ASSIGN = re.compile(r'(?:\bdefines\s*,\s*|\bdefines\s*=\s*)"([A-Za-z_][A-Za-z0-9_]*)')
# Only preprocessor lines: a comment or a doc line that happens to contain the word "defined" is not a
# reader, and treating it as one made the gate report its own prose.
PP_LINE = re.compile(r"^\s*#\s*(if|ifdef|ifndef|elif)\b")
READER = re.compile(r"^\s*#\s*(?:ifdef|ifndef)\s+([A-Za-z_][A-Za-z0-9_]*)")
DEFINED_ANY = re.compile(r"\bdefined\s*\(?\s*([A-Za-z_][A-Za-z0-9_]*)")

LUA_ROOTS = ("xmake.lua", "xmake", "Engine", "Example", "test")
def submodule_paths() -> tuple[str, ...]:
    """The gitlinks .gitmodules declares: other repositories, out of this gate's scope.

    Submodule defines are theirs to name. A violation there cannot be repaired by a commit in
    this repository, so reporting one is a permanent red nobody can act on.
    """
    proc = launch.probe(["git", "config", "-f", ".gitmodules", "--get-regexp",
                         r"^submodule\..*\.path$"],
                        cwd=REPO, capture_output=True, text=True, check=False)
    return tuple(sorted(line.split(None, 1)[1] for line in proc.stdout.splitlines() if line.strip()))


SUBMODULE_PATHS = submodule_paths()


# Submodules are other repositories: their defines are theirs to name, and a violation there
# cannot be repaired by a commit in this one. They are out of scope, not exempt.
DIRTY = {".git", "build", "build_cache", ".xmake", ".worktree", "node_modules", ".cache"}


def git_grep(pattern: str, roots: tuple[str, ...]) -> list[tuple[str, int, str]]:
    """Grep with a git pathspec so Engine/ThirdParty is excluded by rule, not by string suffix.

    Submodules are excluded on purpose: they are separate repositories, so a violation there cannot be
    fixed by a commit in this one. The parent pathspec already stops at a gitlink.
    """
    def parse(stdout: str, prefix: str) -> list[tuple[str, int, str]]:
        # git grep -n prints "path:lineno:text" -- three fields. Splitting into four made every hit look
        # malformed and the consumption half silently report zero references.
        rows = []
        for line in stdout.splitlines():
            parts = line.split(":", 2)
            if len(parts) == 3 and parts[1].isdigit():
                rows.append((prefix + parts[0], int(parts[1]), parts[2]))
        return rows

    argv = ["git", "-c", "core.quotepath=off", "grep", "-nI", "-E", pattern, "--", *roots]
    proc = launch.probe(argv, cwd=REPO, capture_output=True, text=True, check=False)
    if proc.returncode not in (0, 1):  # 1 == no match
        print(proc.stderr.strip(), file=sys.stderr)
        raise SystemExit(2)
    return parse(proc.stdout, "")


def owner_prefix(rel: str) -> str | None:
    """The prefix the directory owning rel may emit, or None if it owns nothing of ours."""
    candidates = [d for d in OWNER_PREFIXES if rel == d or rel.startswith(d + "/")]
    if not candidates:
        return None
    return OWNER_PREFIXES[max(candidates, key=len)]


def build_files() -> list[Path]:
    """Every build file that can emit a define, without walking build output or the git metadata."""
    files = []
    for path in REPO.rglob("*.lua"):
        rel = path.relative_to(REPO)
        rel_posix = rel.as_posix()
        if any(rel_posix == sub or rel_posix.startswith(sub + "/") for sub in SUBMODULE_PATHS):
            continue
        if any(part in DIRTY for part in rel.parts):
            continue
        if not rel.parts or rel.parts[0] not in LUA_ROOTS:
            continue
        if path.name.endswith("xmake.lua") or "xmake" in rel.parts:
            files.append(path)
    return sorted(files)


def scan_emissions() -> tuple[dict[str, list[str]], list[str]]:
    """Every literal define name emitted by a build file, grouped by owning prefix."""
    emitted: dict[str, list[str]] = {}
    violations: list[str] = []
    for path in build_files():
        rel = path.relative_to(REPO).as_posix()
        prefix = owner_prefix(rel)
        if prefix is None:
            continue  # a build file in a directory that emits nothing of ours
        try:
            text = path.read_text(encoding="utf-8")
        except (UnicodeDecodeError, OSError):
            continue
        for match in DEFINE_CALL.finditer(text):
            # add_defines(...) is one logical call. Reading to the end of that line covers every call in
            # this tree, and a multi-line call passes a table whose names still appear on the first line.
            end = text.find("\n", match.end())
            tail = text[match.end():end if end >= 0 else len(text)]
            for name in EMITTED_QUOTED.findall(tail) + DEFINE_ASSIGN.findall(tail):
                if name in ALLOWED_DEFINES:
                    continue  # a platform macro we pass through, not one we own
                emitted.setdefault(prefix, []).append(name)
                if not name.startswith(prefix):
                    lineno = text.count("\n", 0, match.start()) + 1
                    violations.append("EMIT  " + rel + ":" + str(lineno) + "  " + name
                                      + "  (must start with " + prefix + ")")
    return emitted, violations


# Library-shaped plugins that no xmake graph builds today. Their switches are real and must stay
# prefixed (the point of this gate), but nothing emits them, so the consumption half has to know they exist
# by name instead of pretending the build emits them.
UNBUILT_PLUGIN_SWITCHES = {
    "BUILD_SHARED_TEST_CC": "Engine/Plugins/test.cc is commented out of Plugins.xmake.lua, so the windows shared rule never emits it; this is the spelling that rule produces for that target",
    "TEST_CC_SHARED": "Engine/Plugins/test.cc is commented out of Plugins.xmake.lua; the switch stays "
                      "prefixed for the day it is turned on",
    "TEST_CC_BUILD_SHARED": "same library as TEST_CC_SHARED (the export/import side)",
}


def source_defined() -> set[str]:
    """Names a header defines itself, so no build file has to emit them.

    Two kinds live here and neither is a build define: include guards, and the normalization tables that
    turn a legacy spelling into the current one (Core/Profiling/Profiling.h maps YA_PROFILE_* and YA_PERF_*
    onto YA_PROFILING_*). Reading them is not a rename half-done -- the #define is in the same header that
    guards on it.
    """
    pattern = r"^[[:space:]]*#[[:space:]]*define[[:space:]]+[A-Za-z_]"
    names: set[str] = set()
    define_line = re.compile(r"^\s*#\s*define\s+([A-Za-z_][A-Za-z0-9_]*)")
    for _, _, line in git_grep(pattern, ("*.h", "*.hpp", "*.cpp", "*.inl", "*.cc", "*.mm")):
        match = define_line.match(line)
        if match:
            names.add(match.group(1))
    return names


def scan_readers(emitted: set[str]) -> tuple[int, list[str]]:
    """Every #ifdef / #if defined() identifier must be emitted by a build file or allowlisted."""
    # git grep speaks POSIX ERE ([[:space:]], no \s); PP_LINE below re-checks each hit with Python's
    # dialect, because the two regex languages are not the same one. Every preprocessor conditional line
    # is fetched here and filtered in Python, so the dialect boundary sits in one place.
    pattern = r"^[[:space:]]*#[[:space:]]*(if|ifdef|ifndef|elif)"
    hits = git_grep(pattern, ("*.h", "*.hpp", "*.cpp", "*.inl", "*.cc", "*.mm"))
    self_defined = source_defined()
    # An emission ending in "_" is a family built at configure time (BUILD_SHARED_<TARGET>):
    # a reader of any member is satisfied by it. Matching the family keeps this from becoming
    # a list of names to maintain as targets are added.
    families = {name for name in emitted if name.endswith("_")}
    violations: list[str] = []
    checked = 0
    for path, lineno, line in hits:
        if not PP_LINE.match(line):
            continue
        for name in READER.findall(line) + DEFINED_ANY.findall(line):
            if not name or name in ("defined",):
                continue
            checked += 1
            # An emission that ends in "_" is a family built at configure time
            # (BUILD_SHARED_<TARGET>), so a reader of any member is satisfied by it. Matching
            # the family instead of each future member is what keeps this from becoming a list
            # of names to maintain.
            if (name in emitted or name in ALLOWED_DEFINES or name in self_defined
                    or name in UNBUILT_PLUGIN_SWITCHES
                    or any(name.startswith(family) for family in families)):
                continue
            violations.append("READ  " + path + ":" + str(lineno) + "  " + name
                              + "  (no build file emits it: prefix it, emit it, or allowlist it with a reason)")
    return checked, violations


def main() -> int:
    emitted_by_prefix, emit_violations = scan_emissions()
    emitted = set().union(*emitted_by_prefix.values()) if emitted_by_prefix else set()
    reader_count, read_violations = scan_readers(emitted)

    violations = emit_violations + read_violations
    for line in violations:
        print(line)
    if violations:
        print()
        print("macro prefix: " + str(len(violations)) + " violation(s) ("
              + str(len(emit_violations)) + " emission, " + str(len(read_violations)) + " reader)")
        return 1

    summary = ", ".join(p + "=" + str(len(names)) for p, names in sorted(emitted_by_prefix.items()))
    print("macro prefix: ok (" + str(len(emitted)) + " emitted defines [" + summary + "], "
          + str(reader_count) + " reader references, " + str(len(ALLOWED_DEFINES)) + " allowlisted)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
