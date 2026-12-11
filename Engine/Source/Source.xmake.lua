-- ============================================================================
-- Engine source root.
--
-- Source is organized into two tiers, each module living in its own
-- directory with a self-describing xmake.lua:
--
--   Framework/     engine-agnostic reusable capability layer (Core / RHI /
--                  App / GUI / Render / Scripting / Resource / Scene /
--                  Physics / ECS)
--   Applications/  assembled app forms (GameRuntime / GameEditor)
--
-- This file only provides one thin helper for the genuinely shared parts
-- (export-macro injection + unity rule) and wires the tier directories up.
-- Everything module-specific -- target name, kind, sources, deps, packages,
-- include roots, exclusions -- is written explicitly in each module's own
-- xmake.lua so the build shape is readable without jumping through helpers.
-- ============================================================================

-- Engine/Source, captured before module files are included below.
local YA_SOURCE_ROOT = os.scriptdir()

--- The stack-trace model this build compiles: "std" | "boost" | "execinfo" | "noop".
---
--- The option carries the REQUEST, not the answer: its default is "auto", a word no backend
--- is spelled as, because xmake writes set_default into the configuration at check time and
--- get_config is never nil afterwards. A platform expression in set_default is evaluated
--- before the platform is known (it always sees false), and a constant default would decide
--- the model here before this function ever ran. Resolving here is what makes is_plat()
--- authoritative, since this runs inside a target script.
---
--- std stays an explicit opt-in. boost is fetched only when it is the resolved model, which on
--- Windows is the default because a Noop build there reports a crash as one exit code with no
--- frames; a machine that cannot fetch it keeps building by asking for --ya_stacktrace=noop.
function ya_stacktrace_model()
    local requested = get_config("ya_stacktrace")
    local mode = requested
    if mode == nil or mode == "auto" then
        mode = is_plat("windows") and "boost" or (is_plat("wasm") and "noop" or "execinfo")
    end
    -- execinfo is a POSIX API; a host without <execinfo.h> cannot compile that backend.
    if mode == "execinfo" and (is_plat("windows") or is_plat("wasm")) then
        mode = "noop"
    end
    if mode == "boost" and is_plat("wasm") then
        error("--ya_stacktrace=boost is not available on wasm: there is no boost package for that platform")
    end
    return mode
end

--- Module target kind shared by every engine module: the same sources,
--- deps and package lists serve both linkage forms.
---   shared:   every module is its own shared library
---   monolith: modules become static and link into each product exe
--- @return string "shared" or "static"
function ya_target_kind()
    return (get_config("ya_linkage") or "shared") == "monolith" and "static" or "shared"
end

--- Kind for aggregate/meta facade targets that carry no sources of their
--- own: a real shared library in shared mode (compat facade), a pure
--- dependency group (phony, no archive) in monolith mode.
-- 根据 `ya_linkage` 配置决定元构建的目标类型。
-- 当配置为 `monolith`（单体构建）时返回 `phony`（伪目标），否则返回 `shared`（动态库）。
function ya_meta_kind()
    return (get_config("ya_linkage") or "shared") == "monolith" and "phony" or "shared"
end

--- Routes the target's global C++ allocations through the engine's allocator
--- layer (see Core/Memory/Allocator.h) by compiling the target's own copy of
--- the replaced `operator new` / `operator delete`.
---
--- Every C++ module needs its own copy of the replacement: Mach-O binds an
--- image's undefined `operator new` to that same image, and MSVC gives every
--- DLL its own CRT, so one copy anywhere else would only ever route one
--- module's allocations. All copies forward to the same Core entry points.
---
--- Deliberately unconditional. An earlier version asked for the build mode here
--- and was wrong twice over: xmake evaluates the project description before the
--- mode option is loaded, so at this point `get_config("mode")` is nil and
--- `is_mode("profile")` is false whichever mode is being built -- the guard
--- passed or failed by accident, and the two queries disagreed with each other.
--- One engine allocator that exists only in some builds is not one layer
--- anyway. Which backend it routes to (plain malloc, or the counting one) is
--- decided in C++ from YA_BUILD_MODE_PROFILE, where the mode is visible.
function ya_process_allocator()
    add_files(path.join(YA_SOURCE_ROOT, "Framework/Core/Memory/ProcessAllocatorInstall.cpp"))
end

--- Injects the shared module plumbing into the current target:
---   * the module's own export macro (api_macro), in two halves: this target gets
---     the build side and every dependent gets the import side, so the same macro
---     resolves correctly on both sides of the boundary -- no hand-written macros,
---     no central macro table;
---   * the shared/static switch (YA_SHARED) and the unity-build rule (module
---     sources still need add_files("**.cpp")).
--- The switch follows ya_linkage: in monolith mode modules are static and nothing
--- imports/exports across DLL boundaries, so YA_SHARED=0 makes both halves resolve
--- to empty on every platform (Windows static libs must not see dllexport/dllimport
--- on their own declarations).
--- @param api_macro string e.g. "YA_CORE_API"
function ya_std_module(api_macro)
    local monolith = (get_config("ya_linkage") or "shared") == "monolith"
    if monolith then
        add_defines("YA_SHARED=0", { public = true })
    else
        add_defines("YA_SHARED=1")
        add_defines("YA_SHARED=1", { public = true })
    end
    -- Two halves, because one TU is the build side of exactly one module and the import side
    -- of every module it depends on: a per-TU flag can only describe one of those, and it made
    -- every module import read as 'export' (see Core/Api.h). `interface` reaches dependents
    -- only, so the owning target keeps the build value and consumers get the import value.
    add_defines(api_macro .. "=YA_API_EXPORT_BUILD")
    add_defines(api_macro .. "=YA_API_EXPORT_IMPORT", { interface = true })
    -- Export contract (default hidden, explicit export): a shared module
    -- compiles with hidden default visibility, so only declarations carrying
    -- its api macro (resolved to YA_API_EXPORT) stay in the export table. A
    -- consumer that references an unannotated symbol then fails to link with
    -- "undefined symbol", which names the declaration that needs the macro.
    --
    -- Compile-flag axis, not set_symbols(): xmake's "symbols" axis is shared
    -- with debug info (-g), so setting it to "hidden" would also drop -g.
    -- Windows keeps dllexport/dllimport (Api.h already encodes that); monolith
    -- has no cross-image boundary to protect.
    if not is_plat("windows") and not monolith then
        add_cxflags("-fvisibility=hidden")
        add_cxxflags("-fvisibility-inlines-hidden")
    end
    if get_config("ya_enable_unity-build") then
        add_rules("c++.unity_build", { batchsize = 6 })
    end
    if is_plat("windows") then
        -- Unity-build objects of large modules exceed the default COFF
        -- section limit (C1128); /bigobj is required once sources are
        -- merged into a single translation unit.
        add_cxxflags("/bigobj")
    end

    ya_process_allocator()
end

-- Framework tier (engine-agnostic reusable capability layer), ordered by
-- dependency: Core + RHI at the bottom, then the windowless App main chain
-- (kernel + control plane + optional module system), the renderer-independent
-- Hierarchy base, and the GUI framework (runtime + tooling + host). App must
-- not depend on GUI, window or any app-form semantics; the module system is
-- a separate opt-in target so windowless/GUI-only apps don't have to link it.
includes("./Framework/Core/xmake.lua")
includes("./Framework/Network/xmake.lua")
includes("./Framework/RHI/xmake.lua")
-- SPIR-V -> GLSL text generation. Sits directly on the RHI: its input is
-- already-compiled SPIR-V and its output is source, so neither the GL backend
-- nor Slang is a dependency of it.
includes("./Framework/RHI/ShaderGLSL/xmake.lua")
-- The Slang compiler. It sits above the RHI (the RHI defines the processor interface and ships
-- the cache-only one), so only a caller that compiles at runtime links it.
includes("./Framework/RHI/ShaderSlang/xmake.lua")
includes("./Framework/Render/Resources/xmake.lua")
includes("./Framework/Render/Render2D/xmake.lua")
includes("./Framework/App/Kernel/xmake.lua")
includes("./Framework/App/Control/xmake.lua")
includes("./Framework/App/Module/xmake.lua")
includes("./Framework/Hierarchy/xmake.lua")
includes("./Framework/GUI/xmake.lua")

-- Engine capability modules + app-form tier: engine profile only. The gui
-- profile never pulls ECS/Scene3D/Resource/RenderGraph/Render3D/Physics/Host/
-- Editor (or their sources/packages/shader groups) into the build graph.
if get_config("ya_profile") ~= "gui" then
    includes("./Framework/Scene/Core/xmake.lua")
    includes("./Framework/Scene/Runtime/xmake.lua")
    includes("./Framework/Scene/Serialization/xmake.lua")
    includes("./Framework/Scene/Scene3D/xmake.lua")
    includes("./Framework/Scene/Scene2D/xmake.lua")
    includes("./Framework/Resource/Core/xmake.lua")
    includes("./Framework/Resource/Loader/xmake.lua")
    includes("./Framework/Resource/xmake.lua")
    includes("./Framework/Render/Graph/xmake.lua")
    includes("./Framework/Render/Render3D/xmake.lua")
    includes("./Framework/Resource/Import/xmake.lua")
    includes("./Framework/ECS/Core/xmake.lua")
    includes("./Framework/ECS/Linkage/xmake.lua")
    includes("./Framework/ECS/Systems/xmake.lua")
    includes("./Framework/Script/Lua/xmake.lua")
    includes("./Framework/Physics/xmake.lua")
    includes("./Framework/Physics2D/xmake.lua")
    includes("./Framework/Audio/xmake.lua")
    includes("./Framework/Render/Adapters/xmake.lua")

    -- App-form tier: assembled runtimes/editor shells.
    includes("./Applications/GameRuntime/xmake.lua")
    includes("./Applications/GameEditor/xmake.lua")
end
