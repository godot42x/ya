#!/usr/bin/env python3
"""A callback is a std::function behind a named using -- not a raw function pointer.

Why: `Ret (*)(Args...)` as a stored callback erases what a reader needs. It cannot capture, so
the owning object has to be threaded through as a context pointer by hand; it carries no
lifetime; and a diagnostic prints a parameter list where a name would say what the callback is
for. The shape this project uses is `using XxxCallback = std::function<Ret(Args...)>` plus a
field of that type.

A function pointer is still the right type where the pointer VALUE is data rather than
behaviour: a GL entry point resolved by name, a Lua C function handed across the C API, a dylib
module-table slot, a reflection or companion contract row. Those are allowlisted per symbol
with their reason, so widening this gate is a visible edit rather than a silent acceptance.

Three shapes spell the same syntax and are not stored callbacks, so they are not judged: a call
through a pointer already held (`(*fn)(args)`, `cond ? (*fn)(x) : y`), a function-pointer type
used as a template argument (`std::set<T, bool(*)(T, T)>`), and a cast.

Run: uv run --python 3.12 python -m ya_tools.checks.check_function_pointer
Exit 0 when no unallowlisted declaration remains, 1 otherwise.
"""

from __future__ import annotations

import re
import sys
from pathlib import Path

from ya_tools.paths import REPO_ROOT  # the one path authority

REPO = REPO_ROOT

#: Where our C++ lives. A third-party tree is not ours to judge.
SOURCE_ROOTS = ("Engine/Source", "Engine/Test", "Engine/Programs")

#: The syntax a function-pointer declaration is spelled with: (*name)( or (*)(
POINTER = re.compile(r"\(\s*\*\s*(?:[A-Za-z_][A-Za-z0-9_]*\s*)?\)\s*\(")

#: The pointer is already held and this text invokes it, so it is where it belongs.
CALL_THROUGH = re.compile(r"(?:[=?:,(]|\breturn\s+)\s*$")

#: A function-pointer type written as a template argument or a cast, not as a stored callback.
TYPE_ONLY = re.compile(
    r"(?:std::(?:set|map|unordered_set|unordered_map)\s*<"
    r"|(?:reinterpret|static|const|dynamic)_cast\s*<"
    r"|\bdeclval\s*<)")

#: Where the pointer is a C ABI value: a resolved entry point, a platform callback, a module
#: slot. The pointer itself crosses the boundary, so it must stay a pointer.
C_BOUNDARY_FILES = frozenset({
    "Engine/Source/Framework/RHI/Backend/OpenGL/GLProc.h",
    "Engine/Source/Framework/RHI/0_include/RHI/NativeWindow.h",
    "Engine/Source/Framework/App/Module/0_include/App/Module/Module.h",
    "Engine/Source/Framework/App/Module/0_include/App/Module/ModuleManager.h",
    "Engine/Source/Framework/Core/0_include/Core/Reflection/ValueFacets.h",
    "Engine/Source/Framework/Core/Reflection/CoreValueTypes.cpp",
    "Engine/Source/Framework/Core/0_include/Core/Scripting/ScriptBindings.h",
    "Engine/Source/Framework/Core/Scripting/ScriptBindings.cpp",
    "Engine/Source/Framework/Script/Lua/LuaScriptBinding.cpp",
    "Engine/Source/Framework/ECS/Systems/0_include/ECS/Systems/ScriptInstance.h",
    "Engine/Source/Framework/ECS/Systems/ScriptInstance.cpp",
})

#: Where the pointer is a row in a table the owning system fills: the row IS the value, and
#: the table is built from free functions that must not allocate or capture.
CONTRACT_TABLE_SYMBOLS = frozenset({
    "Engine/Source/Framework/ECS/Core/0_include/ECS/ComponentJson.h|ComponentReflectionTrimFn",
    "Engine/Source/Framework/ECS/Core/0_include/ECS/EntitySceneContract.h|EntityRenameFn",
    "Engine/Source/Framework/ECS/Core/0_include/ECS/EntitySceneContract.h|EntityValidFn",
    "Engine/Source/Framework/Scene/Scene3D/0_include/Scene3D/CompanionRegistry.h|FCompanionPresentFn",
    "Engine/Source/Framework/Scene/Scene3D/0_include/Scene3D/CompanionRegistry.h|FCompanionWireFn",
    "Engine/Source/Framework/Scene/Scene3D/0_include/Scene3D/CompanionRegistry.h|FCompanionSweepFn",
    "Engine/Source/Framework/Render/Render3D/0_include/Render3D/Deferred/DeferredPassInterface.h|DeferredPassBuilderFn",
    "Engine/Source/Framework/GUI/Runtime/Widgets/0_include/GUI/Widgets/UIAnimation.h|read",
    "Engine/Source/Framework/GUI/Runtime/Widgets/0_include/GUI/Widgets/UIAnimation.h|write",
    "Engine/Source/Framework/ECS/Systems/0_include/ECS/Systems/WorldScriptRuntime.h|WorldScriptRuntimeFactory",
    "Engine/Test/Source/Integration/EditorContentOpenerRegistryTest.cpp|OpenerFn",
})


def sources() -> list[Path]:
    files: list[Path] = []
    for root in SOURCE_ROOTS:
        base = REPO / root
        if not base.is_dir():
            continue
        for suffix in ("*.h", "*.hpp", "*.cpp", "*.mm"):
            files.extend(sorted(base.rglob(suffix)))
    return files


def symbol_of(line: str) -> str:
    named = re.search(r"\(\s*\*\s*([A-Za-z_][A-Za-z0-9_]*)\s*\)\s*\(", line)
    if named:
        return named.group(1)
    alias = re.search(r"\busing\s+([A-Za-z_][A-Za-z0-9_]*)\s*=", line)
    if alias:
        return alias.group(1)
    return "(unnamed)"


def judges(line: str) -> bool:
    """Whether one line declares a callback as a raw function pointer."""
    found = POINTER.search(line)
    if not found:
        return False
    before = line[: found.start()]
    if not before.strip() or CALL_THROUGH.search(before):
        return False
    return TYPE_ONLY.search(before) is None


def scan(files: list[Path]) -> list[tuple[str, int, str, str]]:
    found: list[tuple[str, int, str, str]] = []
    for path in files:
        relative = path.relative_to(REPO).as_posix()
        if relative in C_BOUNDARY_FILES:
            continue
        try:
            text = path.read_text(encoding="utf-8", errors="replace")
        except OSError:
            continue
        for lineno, line in enumerate(text.splitlines(), start=1):
            if judges(line):
                found.append((relative, lineno, symbol_of(line), line.strip()))
    return found


def self_test() -> int:
    """Judges text, not the tree: a gate that cannot go red is not a gate."""
    good = [
        "using Callback = std::function<void(entt::entity)>",
        "std::function<void(int)> onFinished;",
        "const auto scanned = (*fn)(args);",
        "const float delta = deltaForOwner ? (*deltaForOwner)(*entry.owner) : deltaSeconds;",
        "                 (*opener)(*_layer, std::move(path));",
        "auto getState = reinterpret_cast<const Probe* (*)()>(loadSymbol(handle, ProbeName));",
    ]
    bad = [
        "void (*onFinished)(int) = nullptr;",
        "using OpenerFn = void (*)(EditorLayer&, std::string);",
        "std::function<void()> pick(bool (*match)(int));",
    ]
    missed = [line for line in bad if not judges(line)]
    wrong = [line for line in good if judges(line)]
    if missed:
        print("self-test: a raw function-pointer declaration was not reported: " + missed[0])
        return 1
    if wrong:
        print("self-test: a legitimate line was reported: " + wrong[0])
        return 1
    print("self-test: ok (red on a raw field, an alias and a parameter; green on std::function,"
          " on a call through a pointer, and on a function-pointer type argument)")
    return 0


def main() -> int:
    if "--self-test" in sys.argv:
        return self_test()

    files = sources()
    violations = [row for row in scan(files)
                  if row[0] + "|" + row[2] not in CONTRACT_TABLE_SYMBOLS]
    for relative, lineno, _, text in violations:
        print("RAW POINTER " + relative + ":" + str(lineno) + "  " + text)
    if violations:
        print()
        print("function pointer: " + str(len(violations))
              + " callback(s) declared as a raw pointer; use std::function behind a named using")
        return 1
    print("function pointer: ok (" + str(len(files)) + " files, "
          + str(len(C_BOUNDARY_FILES)) + " C-boundary files, "
          + str(len(CONTRACT_TABLE_SYMBOLS)) + " contract-table symbols)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
