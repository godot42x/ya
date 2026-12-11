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

-- Script API documentation (summaries + parameter names) is tooling data: the Lua stub generator
-- and the editor's API browser read it, a shipped game does not. It stays on for local/dev builds
-- (what the stub refresh runs against) and can be compiled out for a distribution build.
option("ya_script_doc")
    set_default(true)
    set_showmenu(true)
    set_description("Keep script API documentation (summaries/param names) in the build")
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
--   auto      what this platform should use; the default, and the only value that is not a decision
--   execinfo  POSIX zero-dependency unwinder (verified by StackTraceTest)
--   noop      no unwinder: wasm, and a Windows build that could not get boost
--   std       C++23 <stacktrace>, opt-in
--   boost     Boost.Stacktrace; asking for it (directly, or through auto on Windows) is what
--             makes the configure fetch the package
option("ya_stacktrace")
    -- A constant, not a platform expression: set_default is evaluated before the platform is
    -- known, so an is_plat() expression here always sees false. It is also the value xmake
    -- WRITES into the configuration at check time, so get_config is never nil afterwards --
    -- a constant default therefore decides the model, and the platform rule cannot live in
    -- ya_stacktrace_model() as a nil test. auto keeps the request distinguishable from a
    -- choice, and ya_stacktrace_model() resolves it where is_plat() is authoritative.
    set_default("auto")
    set_showmenu(true)
    set_values("auto", "std", "boost", "execinfo", "noop")
    set_description("Stack trace model: auto (per platform: boost on Windows, execinfo on POSIX, noop on wasm), std (C++23), boost, execinfo, noop")
option_end()

-- Which backends exist is a BUILD axis: the backends whose option is on are the
-- ones whose source trees enter the graph, and the YA_HAVE_*_BACKEND macros they
-- define are the only thing that tells the RHI which concrete types exist. Which
-- of them a run uses is a LAUNCH parameter (--render-api), never a rebuild. Every backend is compiled in by default and the
-- run picks one; turning an option OFF is the exception, for a build that must
-- not carry a backend at all (a shipped bundle, or a tool that tests one of
-- them in isolation). "No backend" is also legal (headless tests), not a
-- fallback to some other API -- a device that is not compiled in cannot be
-- created at runtime either.
option("ya_vulkan")
    set_default(true)
    set_showmenu(true)
    set_description("Vulkan backend (compiled in by default, chosen at run time)")
option_end()

option("ya_opengl")
    set_default(true)
    set_showmenu(true)
    set_description("OpenGL backend (compiled in by default, chosen at run time)")
option_end()

-- Threading model: one build-time switch, two models, the same sources. Not a run-time toggle:
-- a single-threaded product has no pool at all, and the task queue becomes an executor the frame
-- loop drives (Core/Async/Multithreading.h is the only reader).
--   auto: the platform decides -- single-threaded on wasm, multi-threaded everywhere else (default)
--   on:   force the pool (a desktop verification build)
--   off:  force the executor -- also on the desktop, which is what keeps the model testable off-wasm
option("ya_multithreading")
    set_default("auto")
    set_showmenu(true)
    set_values("auto", "on", "off")
    set_description("Threading model: auto runs single-threaded on wasm, multi-threaded on desktop")
option_end()


-- Compile jobs are decided by Script/ya_tools/build/service.py (build/jobs.py), which reads
-- RAM *and* swap headroom and passes -j explicitly. There is deliberately no rule here: a second
-- place computing the budget is how the old one kept adding spill jobs on a machine that was
-- already swapping 8 of its 9 GiB.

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

-- A rebuilt shared dependency must relink its consumers: the export table is link-time input.
-- XMake's link job only lists STATIC dependencies as dependency files
-- (private.action.build.target:get_linkdepfiles), so a changed dylib otherwise leaves every
-- consumer linked against the previous export table until something else relinks it -- a change
-- in visible symbols then surfaces as a runtime `dyld: Symbol not found`, not a link error.
-- Register each shared dependency's artifact (the import library on Windows, which is what the
-- linker actually reads) so a rebuilt dependency dirties the consumer's link step.
after_load(function (target)
    -- Only link steps read a shared dependency's export table. A static archive never embeds a
    -- shared library, so adding the edge there would re-archive it for nothing (the mistake
    -- xmake-io/xmake#7797 removed in the other direction).
    if not (target:is_binary() or target:is_shared()) then
        return
    end
    for _, dep in ipairs(target:orderdeps()) do
        if dep:is_shared() then
            local depfile = dep:artifactfile("implib") or dep:targetfile()
            if depfile then
                target:data_add("linkdepfiles", depfile)
            end
        end
    end
end)

-- Shared xmake packages (SDL3, freetype, ...) are linked via @rpath; copy
-- them next to the produced binaries so the existing @loader_path rpath
-- resolves them without manual DYLD setup. New shared engine packages must
-- be registered here.
after_build(function(target)
    -- Export tables are generated HERE, not by whoever remembers to run --update: a table only a
    -- person refreshes is stale exactly when the ABI moved. It has to live inside this callback:
    -- io is not in scope at project level, so a shared helper function cannot open the stamp.
    --
    -- The hook runs once per target on EVERY build (xmake has no end-of-build hook), so the stamp
    -- file is what makes it free: it records the image mtime that was already tabulated, and a
    -- build that relinked nothing spawns nothing.
    --
    -- Release only: a debug image exports whatever the debug macro set leaves visible, and the
    -- tables describe the shipped surface -- the same reason the gate reads build/*/release.
    if is_mode("release") and target:is_shared() and target:name():startswith("ya-") then
        -- targetfile() is relative to the project root; the hook passes it to a python
        -- process whose cwd is Script/, and to os.mtime from this one. Resolve it here.
        local image = path.absolute(target:targetfile())
        local stampdir = path.join(target:targetdir(), ".export-contract")
        local stamp = path.join(stampdir, path.basename(image) .. ".mtime")
        local mtime = tostring(os.mtime(image) or 0)
        -- os.isfile first: io.readfile raises on a missing directory instead of returning nil,
        -- and before the first relink the stamp directory does not exist yet.
        local tabulated = os.isfile(stamp) and io.readfile(stamp)
        if tabulated ~= mtime then
            local python = path.join(os.projectdir(), is_plat("windows")
                and ".venv/Scripts/python.exe" or ".venv/bin/python")
            if not os.isfile(python) then
                raise("export-contract: " .. python .. " is missing; run ./ya setup")
            end
            -- --update rewrites this one table and prints the rows that moved, so the build log
            -- carries the same diff a reviewer reads in git. A table whose symbols did not change
            -- is rewritten byte for byte: regenerating on a relink must not bless a silent ABI
            -- change, it must only make the change visible.
            os.execv(python, {
                "-m", "ya_tools.checks.check_export_contract", "--update", "--quiet",
                "--image", image,
            }, { curdir = path.join(os.projectdir(), "Script") })
            os.mkdir(stampdir)
            io.writefile(stamp, mtime)
        end
    end

    if is_plat("macosx") then
        local pkgroot = path.join(os.getenv("HOME") or "", ".xmake", "packages")
        for _, name in ipairs({ "libsdl3", "freetype" }) do
            for _, libfile in ipairs(os.files(path.join(pkgroot, name:sub(1, 1), name, "**/*.dylib"))) do
                os.cp(libfile, target:targetdir())
            end
        end
    end

    local vulkan = target:pkg("vulkansdk")
    if not vulkan then
        return
    end

    -- Windows: the SDK changed from one monolithic slang.dll to a loader beside
    -- slang-compiler.dll. A copy left in the target directory from the old SDK shadows the
    -- matching runtime and the process throws inside Slang at the first push-constant module.
    -- Copy the current SDK's runtime set and overwrite any stale same-name file.
    if is_plat("windows") then
        for _, bindir in ipairs(vulkan:get("bindirs") or {}) do
            for _, dll in ipairs(os.files(path.join(bindir, "slang*.dll"))) do
                if not path.filename(dll):match("d%.dll$") then
                    local dest = path.join(target:targetdir(), path.filename(dll))
                    if not os.isfile(dest) or os.filesize(dest) ~= os.filesize(dll) then
                        os.cp(dll, target:targetdir())
                    end
                end
            end
        end
        return
    end

    -- The vendored Vulkan SDK is not an xmake package install: it is linked from its own
    -- install dir and the images name @rpath/libslang* and @rpath/libvulkan*, so those two
    -- families need to sit beside the binaries for the same reason. No rule did that, so a
    -- fresh configure produced a runtime that only started after someone copied them by hand.
    -- Kept in place once copied: a matching size means the SDK has not moved since.
    for _, linkdir in ipairs(vulkan:get("linkdirs") or {}) do
        for _, pattern in ipairs({ "libslang*.dylib", "libvulkan*.dylib" }) do
            for _, libfile in ipairs(os.files(path.join(linkdir, pattern))) do
                local dest = path.join(target:targetdir(), path.filename(libfile))
                if not os.isfile(dest) or os.filesize(dest) ~= os.filesize(libfile) then
                    os.cp(libfile, target:targetdir())
                end
            end
        end
    end
end)


set_policy("build.warning", true)
set_warnings("all", "extra")
-- Mismatched class/struct forward declarations are an MSVC ABI hazard
-- (C4099 / -Wmismatched-tags), and out-of-order designated initializers are a
-- C7560 hazard Clang only warns about: promote both to errors everywhere.
if is_plat("windows") then
    add_cxflags("/we4099")
else
    add_cxflags("-Werror=mismatched-tags")
    -- reorder-init-list is a Clang warning; GCC rejects the -Werror= spelling outright.
    -- macOS is always Clang, and Linux opts in by selecting the clang toolchain.
    if is_plat("macosx") or get_config("toolchain") == "clang" then
        add_cxxflags("-Werror=reorder-init-list")
    end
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

if has_config("ya_script_doc") then
    add_defines("YA_SCRIPT_DOC_ENABLED=1")
else
    add_defines("YA_SCRIPT_DOC_ENABLED=0")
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
