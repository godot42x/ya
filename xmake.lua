add_rules("mode.debug", "mode.releasedbg", "mode.release", "mode.profile")
add_rules("plugin.compile_commands.autoupdate", {outputdir = "."})
set_languages("c++20")

-- Product profile: which product line enters the build graph.
--   engine: full 3D engine (Game line + Host + Editor)
--   gui:    lightweight 2D framework (Core/RHI/Vulkan/GUI + minimal host)
option("ya_profile")
    set_default("engine")
    set_showmenu(true)
    set_values("engine", "gui")
    set_description("Product profile: engine (full 3D) or gui (lightweight 2D)")
option_end()

-- Module linkage: how module targets are built.
--   shared:   every module is its own shared library (DLL/dylib)
--   monolith: modules become static and are linked into each product exe
option("ya_linkage")
    set_default("shared")
    set_showmenu(true)
    set_values("shared", "monolith")
    set_description("Module linkage: shared module libraries or static monolith")
option_end()

-- Stack trace model: one interface (Core/StackTrace.h), four models, exactly one compiled.
--   execinfo  POSIX zero-dependency unwinder (the default where it exists; verified by StackTraceTest)
--   noop      no unwinder: Windows (no <execinfo.h>, and <stacktrace> is C++23-only and unverified here) and wasm
--   std       C++23 <stacktrace>, opt-in
--   boost     Boost.Stacktrace, opt-in ONLY: asking for it is what makes the configure fetch the package
option("ya_stacktrace")
    set_default((is_plat("windows") or is_plat("wasm")) and "noop" or "execinfo")
    set_showmenu(true)
    set_values("std", "boost", "execinfo", "noop")
    set_description("Stack trace model: execinfo (POSIX default), noop (Windows/wasm default), std (C++23), boost (opt-in, fetches the package)")
option_end()

-- Per-job RSS is what decides whether this rule helps or starves the machine.
-- Measured on this tree (10-core / 16 GiB, release, unity builds): one clang
-- frontend peaks at 60-70 MB, so the old 1536 MB guess was ~20x too high and
-- collapsed a 10-core box to 4 compile jobs. 512 MB keeps a 4x margin over the
-- measured peak and still bounds 10 jobs to ~5 GiB of the ~12 GiB budget.
-- Cap from physical RAM (minus a reserve for the OS and editor) and from memory
-- that is reclaimable right now, then allow two extra jobs to spill into swap.
-- An explicit `xmake -j N` is left unchanged.
rule("ya.macos.compile_jobs")
    set_kind("project")
    before_build(function ()
        if os.host() ~= "macosx" then
            return
        end
        import("core.base.option")
        local options = option.options()
        if options.jobs ~= nil then
            return
        end

        local per_job_mb = 512
        local reserve_mb = 3072
        local total_mb = os.meminfo("totalsize") or 0
        local avail_mb = os.meminfo("availsize") or total_mb
        local ncpu = os.cpuinfo("ncpu") or 1

        local function jobs_for(mb)
            if mb <= 0 then
                return 1
            end
            return math.max(1, math.floor(mb / per_job_mb))
        end

        local cap = math.min(ncpu, jobs_for(total_mb - reserve_mb), jobs_for(avail_mb))
        cap = math.max(1, cap)
        -- Two jobs past the RAM budget; the rest stays on physical memory.
        local swap_jobs = 2
        cap = math.min(ncpu, cap + swap_jobs)
        local default_jobs = os.default_njob()
        if cap >= default_jobs then
            return
        end

        options.jobs = tostring(cap)
        cprint(
            "${bright}macos: compile jobs %d (xmake default %d; %.1f GiB free / %.1f GiB)${clear}",
            cap,
            default_jobs,
            avail_mb / 1024,
            total_mb / 1024)
    end)
rule_end()
add_rules("ya.macos.compile_jobs")

-- NOTE (macOS Vulkan SDK): installed by Script/ya_tools/environment/setup_vulkan_sdk_macos.py into
-- the MAIN project's repo-local dir Engine/ThirdParty/VulkanSDK (real files;
-- $YA_CACHE_ROOT / git config ya.cacheRoot / $YA_VULKAN_SDK_ROOT override the
-- main project); linked worktrees expose it as a symlink at
-- Engine/ThirdParty/VulkanSDK/<version>/macOS, auto-discovered by
-- Xmake/package/vulkan/xmake.lua so multiple worktrees / parallel agents
-- share one SDK copy. Deleting the main project removes everything; nothing
-- is written to system directories. No setup-env.sh sync step is required.

if is_plat("windows") then
    set_exceptions("cxx")
    set_runtimes("MD") -- use dynamic CRT to match VulkanSDK prebuilt libs (slang, spirv-cross)
end

-- Shared xmake packages (SDL3, freetype, ...) are linked via @rpath; copy
-- them next to the produced binaries so the existing @loader_path rpath
-- resolves them without manual DYLD setup. New shared engine packages must
-- be registered here.
after_build(function(target)
    if not is_plat("macosx") then
        return
    end
    local pkgroot = path.join(os.getenv("HOME") or "", ".xmake", "packages")
    for _, name in ipairs({ "libsdl3", "freetype" }) do
        for _, libfile in ipairs(os.files(path.join(pkgroot, name:sub(1, 1), name, "**/*.dylib"))) do
            os.cp(libfile, target:targetdir())
        end
    end
end)


set_policy("build.warning", true)
set_warnings("all", "extra")
-- Mismatched class/struct forward declarations are an MSVC ABI hazard
-- (C4099 / -Wmismatched-tags): promote to errors everywhere.
if is_plat("windows") then
    add_cxflags("/we4099")
else
    add_cxflags("-Werror=mismatched-tags")
end
if is_plat("windows") then
    add_cxxflags(
        "/utf-8"    --  Enable UTF-8 source code support for Unicode characters
    )
    if is_mode("debug") then
        add_cxflags(
             "/wd4251"   --  needs to have dll-interface to be used by clients of class
            , "/wd4100" --  unreferenced formal parameter
            , "/wd4267" --  conversion from 'size_t' to 'type', possible loss of data
            , "/wd4819" --  character that cannot be represented in the current code page
            , "/JMC"  -- only jump to my codes when f11(not into std codes)

        )
        add_ldflags(
        -- "/ignore:4099" -- PDB not found
        )
    end

end

if is_mode("debug") then
    add_defines("YA_BUILD_MODE_DEBUG")
elseif is_mode("releasedbg") then
    add_defines("YA_BUILD_MODE_RELEASEDBG")
elseif is_mode("profile") then
    add_defines("YA_BUILD_MODE_PROFILE")
else
    add_defines("YA_BUILD_MODE_RELEASE")
end

if is_mode("debug") or is_mode("releasedbg") then
    add_defines("YA_BUILD_DEBUG")
else
    add_defines("YA_BUILD_NO_DEBUG")
end

if is_mode("profile") or is_mode("debug") then
    add_defines("YA_PROFILING_CONDITIONAL")
else
    add_defines("YA_PROFILING_DISABLED")
end


includes("./xmake/rule.lua")
includes("./xmake/package/xmake.lua")
includes("./Engine/YA.xmake.lua")
-- Legacy standalone test targets (Test/*.cpp) depend on the full engine
-- aggregate; they are engine-profile only.
if get_config("ya_profile") ~= "gui" then
    includes("./test/Test.xmake.lua")
end

-- add_rules("SourceFiles")

set_rundir(os.scriptdir())



-- Example products: the standalone GUI examples (GUIFrameworkSmoke /
-- GUIWorkbench) build in both profiles; the 3D project examples are
-- engine-profile only (guarded inside Example/Example.xmake.lua).
includes("./Example/Example.xmake.lua")
