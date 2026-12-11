local ya_profile = get_config("ya_profile") or "engine"

--- Whether this configure compiles the Vulkan backend. Read through this
--- function, never by asking whether ya-rhi-vulkan is a dependency: the
--- dependency list is a CONSEQUENCE of the answer, so reading it back is how a
--- target ends up agreeing with itself instead of with the configuration.
function ya_has_vulkan_backend()
    return has_config("ya_vulkan")
end

--- Whether this configure compiles the OpenGL backend target. The target
--- carries the RHI resource types; the device/context and the command sink are
--- brought over in later steps (see .agents/plan/opengl-backend/plan.md), so a
--- configure that enables it builds and links today, while IRender::create
--- still reports OpenGL as unavailable until the device exists.
function ya_has_opengl_backend()
    return has_config("ya_opengl")
end

--- Whether this build is multi-threaded (one pool) or single-threaded (an executor the frame
--- drives). A platform fact with a verification override, like the backend gates above: wasm
--- has no threads to give, the desktop keeps the pool, and --ya_multithreading=off on a desktop
--- is what makes the single-threaded model testable off-wasm.
function ya_has_multithreading()
    local choice = get_config("ya_multithreading") or "auto"
    if choice == "on" then
        return true
    end
    if choice == "off" then
        return false
    end
    return not is_plat("wasm")
end

-- One define, always present, so a consumer that forgot the policy header fails loudly instead
-- of silently taking the desktop default. Emitted before the targets below are created.
if ya_has_multithreading() then
    add_defines("YA_ENABLE_MULTITHREADING=1")
else
    add_defines("YA_ENABLE_MULTITHREADING=0")
end

--- The RHI backend aggregate every module that constructs render objects links.
--- Concrete backends are reached through ya-rhi-backends; naming a concrete
--- target directly is how a module kept a hard dependency on a backend it
--- must build without. The aggregate public-depends on the glue and on each
--- enabled backend, so one name is the whole closure.
--- @return string[]
function ya_rhi_backend_deps()
    return { "ya-rhi-backends" }
end

--- Adds ya_rhi_backend_deps() to the current target. Call inside a target block:
--- add_deps with a bare table is ambiguous with its options table, so the call
--- is spelled out rather than relying on that overload.
--- @param opts table|nil add_deps options (e.g. { public = true })
function ya_add_rhi_backend_deps(opts)
    for _, dep in ipairs(ya_rhi_backend_deps()) do
        if opts then
            add_deps(dep, opts)
        else
            add_deps(dep)
        end
    end
end

-- <windows.h> defines min()/max() as macros, which breaks std::max/std::min in every
-- TU that reaches the SDK headers. This is global rather than per-target because
-- targets outside the engine aggregate (ya-game-runtime, programs) include those
-- headers too, and a private define on one target never reaches them.
if is_plat("windows") then
    add_defines("NOMINMAX")
end

includes("./Plugins/Plugins.xmake.lua")
includes("./Shader/Shader.xmake.lua")
includes("./ThirdParty/ThirdParty.xmake.lua")
-- Engine test runner + GUI closure test (engine-only targets are guarded
-- inside Engine/Test/xmake.lua; the closure test must exist in gui profile).
includes("./Test/Test.xmake.lua")
includes("./Source/Source.xmake.lua")

-- Engine product line entry points (runtime, examples) are engine-profile
-- only; the gui profile ships the GUI modules + minimal host.
if ya_profile ~= "gui" then
    includes("./Programs/Programs.xmake.lua")
end

-- Package closure per profile: the gui profile only resolves the packages
-- its targets actually declare (Core/RHI/Vulkan/GUI). 3D-only packages
-- (assimp/tinygltf/Jolt/sol2/quickjs/glad/...) never enter a gui build.
add_requires(
    "spdlog"
    , "glm"
    , "nlohmann_json v3.12.0"
    , "freetype"
    , "stb"
    , "ktx"
    , "cxxopts"
    , "asio"
    -- The GL backend loader is a header plus a small static loader with no
    -- build cost, and a GUI-class configure can be the one that wants it, so it
    -- stays out of the profile gate below. Pinned to the 0.1 generation because
    -- that is the include layout (<glad/glad.h>) the GL sources are written
    -- against; the 2.x package ships <glad/gl.h> under the same name.
    , "glad v0.1.36"
)
if ya_profile ~= "gui" then
    add_requires(
        "libsdl3_image"
        , "tinygltf v2.9.6"
        , "lua v5.4.8"
        , "sol2 v3.5.0"
        , "joltphysics v5.5.0"
        , "box2d v3.1.1"
        , "quickjs-ng v0.15.1"
    )
end

add_requireconfs("freetype", {
    system = false,
    configs = {
        -- FontManager (GUI) and the imgui freetype extension both use
        -- freetype; a shared image avoids duplicating the library.
        shared = true,
    },
})
-- TEMP(unblock install): pin to cached versions while github downloads stall
add_requireconfs("cmake", {
    version = "4.2.3",
})


-- Stack trace: the package is requested ONLY for the boost model, because requesting it is what downloads it.
-- A default that pulls 100 MB is not a default; execinfo is the zero-dependency model auto resolves to on POSIX.
if ya_stacktrace_model() == "boost" then
    add_requires("boost", {configs = {stacktrace = true}})
end

add_requires("libsdl3", {
    configs = {
        debug = is_mode("debug"),
        -- Single shared SDL image: several module dylibs (core window/input,
        -- imgui backend) consume SDL. A static copy per dylib duplicates the
        -- whole library (incl. ObjC classes) and splits global state.
        shared = true,
    }
})
if ya_profile ~= "gui" then
    add_requires("assimp v6.0.4", {
        configs = {
            shared = false,
            runtimes = "MD",
            cxxflags = "-std=c++20",
        }
    })
end





add_requires("vulkansdk", {
    configs = {
        utils = {
            -- "VkLayer_khronos_validation", -- import layer
            "slang",
            "spirv-cross-core",
            "spirv-cross-util",
            "spirv-cross-reflect",
            -- CompilerGLSL: the GLSL text backend. Vulkan builds never call it,
            -- but the same SDK must supply it for the GL runtime translator and
            -- the offline bake, so it is fetched here beside the reflection libs.
            "spirv-cross-glsl",
        }
    }
})
add_requires("vulkan-memory-allocator v3.3.0")
add_requires("entt v3.15.0", {
    -- configs = {
    -- debug = is_mode("debug"),
    -- }
})

option("ya_enable_unity-build")
do
    set_default(true)
end

local function check_runtime_source_isolation()
    local forbiddenIncludes = {
        { pattern = "#include%s*[<\"]%s*Editor/", label = "Editor" },
    }
    local sourceRoot = path.join(os.scriptdir(), "Source")
    local sourceFiles = os.files(path.join(sourceRoot, "**.h"))
    table.join2(sourceFiles, os.files(path.join(sourceRoot, "**.cpp")))

    for _, sourceFile in ipairs(sourceFiles) do
        if not sourceFile:find("/Editor/", 1, true) then
            local contents = io.readfile(sourceFile):lower()
            for _, forbidden in ipairs(forbiddenIncludes) do
                if contents:find(forbidden.pattern) then
                    raise("ya-runtime isolation violation: %s includes %s", sourceFile, forbidden.label)
                end
            end
            local guiForbiddenIncludes = {
                { pattern = "#include%s*[<\"]%s*imgui%.h", label = "ImGui" },
                { pattern = "#include%s*[<\"]%s*imguihelper%.h", label = "ImGuiHelper" },
                { pattern = "#include%s*[<\"]%s*imguizmo", label = "ImGuizmo" },
            }
            for _, forbidden in ipairs(guiForbiddenIncludes) do
                if contents:find(forbidden.pattern) then
                    raise("ya-runtime isolation violation: %s includes %s", sourceFile, forbidden.label)
                end
            end
        end
    end
end



-- ==========================================================================
-- Module libraries (engine modularization).
-- Per-module targets live next to their sources, organized in two tiers:
-- Framework/ (engine-agnostic reusable capabilities) and Applications/
-- (assembled app forms). Modules are shared libraries themselves; `ya-engine`
-- is the transition-period aggregate that re-exports the Framework tier as
-- public deps so editor / examples / tests keep linking one entry point. The
-- Applications tier is deliberately not re-exported; see the dep list below.
-- ==========================================================================

-- The engine aggregate facade is an engine-profile concept; the gui profile
-- aggregates through ya-gui-framework instead.
if ya_profile ~= "gui" then
target("ya-engine")
do
    set_kind(ya_meta_kind())
    local monolith = (get_config("ya_linkage") or "shared") == "monolith"
    add_defines(monolith and "YA_SHARED=0" or "YA_SHARED=1")
    -- Module export macros reach this aggregate through each module's public
    -- define (ya_std_module), so its precompiled header parses every engine
    -- header without a second, hand-maintained macro list here.
    -- Consumers (editor / examples / tests) link the import side.
    add_defines(monolith and "YA_SHARED=0" or "YA_SHARED=1", { public = true })
    before_build(function(target)
        check_runtime_source_isolation()
    end)

    -- The aggregate carries no engine TU of its own; every engine source
    -- lives in a module target (single-header third-party implementations are
    -- owned by their consuming modules). The only file here is the aggregate
    -- anchor TU (Module.cpp) that gives the shared facade a DLL entry point.
    add_files("./Module.cpp", { unity_ignored = true })

    add_headerfiles("./Source/**.h")
    set_pcheader("./Source/Framework/Core/0_include/Core/Common/FWD.h")

    -- Only the human-readable header root is a compiler input. Generated/meta
    -- (reflection JSON, stamps) is machine product and must never be on an
    -- include path; Generated/0_include/Common reaches consumers through ya-rhi.
    add_includedirs("./Shader/Slang/Generated/0_include", { public = true })

    -- Public deps: consumers linking ya-engine transitively link every module
    -- shared library and receive each module's public include/define config.
    --
    -- Engine capabilities only. `ya-game-runtime` is an assembled app form (the
    -- game shell), not a capability, so it is not re-exported: a consumer of
    -- "the engine" must not silently acquire the game shell's include roots and
    -- link line. Whoever *is* that app form names it directly -- the runtime
    -- executable, the editor module, the examples that host it, the test
    -- runner -- which also makes those edges visible in the build graph.
    -- ya-game-editor is the same case and was never re-exported here.
    add_deps(
        "ya-foundation-core",
        "ya-app-kernel",
        "ya-app-control",
        "ya-module-manager",
        "ya-rhi",
        "ya-hierarchy",
        "ya-gui-framework",
        "ya-scene-core",
        "ya-scene-runtime",
        "ya-scene-serialization",
        "ya-scene-3d",
        "ya-scene-2d",
        "ya-ecs-core",
        "ya-ecs-systems",
        "ya-component-linkage",
        "ya-render-ecs-adapters",
        "ya-resource-core",
        "ya-resource-loader",
        "ya-resource-runtime",
        "ya-render-graph",
        "ya-render-3d",
        "ya-physics",
        { public = true })
    -- The backend is part of "the engine" only when this configure compiles it.
    ya_add_rhi_backend_deps({ public = true })
    add_deps("utility.cc", "log.cc", "reflects-core", { public = true })

    if is_plat("windows") then
        -- Debug 模式下禁用链接器优化，保留所有代码（包括静态初始化）
        if is_mode("debug") then
            add_ldflags("/OPT:NOREF", "/OPT:NOICF", { force = true })
        end
    end

    add_packages("stb")
    add_packages("tinygltf")
    add_packages("libsdl3", { public = true })
    add_packages("libsdl3_image")
    add_packages("asio")
    add_packages("glm", { public = true })
    add_packages("ktx")

    -- Vulkan is a backend, not an engine-wide capability: the aggregate carries
    -- its SDK only when this configure compiles that backend, so a GL-only
    -- build links no Vulkan loader. The backend target names the package for
    -- itself either way.
    if ya_has_vulkan_backend() then
        add_packages("vulkansdk", { public = true })
        add_packages("vulkan-memory-allocator", { public = true })
    end
    add_packages("glad")
    add_packages("cxxopts", { public = true })
    add_packages("entt", { public = true })
    add_packages("freetype")
    add_packages("nlohmann_json", { public = true })
    add_packages("joltphysics")
    add_packages("quickjs-ng")

    -- Add subsystem specification to fix LNK4031 warning
    if is_plat("windows") then
        add_ldflags("/subsystem:console")
        add_syslinks("ws2_32")
        -- public: <windows.h> defines min/max as macros, and every target that
        -- reaches it (ya-game-runtime included) needs them out of the way before
        -- std::max/std::min appear. A private define only covers this target.
        add_defines("NOMINMAX", { public = true })
        add_cxxflags("/utf-8")      -- Enable UTF-8 source code support for Unicode characters
        add_cxxflags("/Zm1000")     -- the memory allocation for compiler increased to 1000MB
        add_ldflags("/ignore:4099") -- warning LNK4099, eg: PDB 'ya.pdb' was not found with 'ya.exe'
        add_cxxflags("/bigobj")
        if is_mode("debug") then
            add_ldflags("/ignore:4324") -- eg:  warning C4324: 'ya::PhongMaterialSystem::PointLightData': structure was padded due to alignment specifier
            add_cxxflags("/O0")         -- disable optimization
        end
    end

    before_run(function(target)
        print("before run", target:name())
        print("removing sdl log files")
        os.rm("$(projectdir)/ya.*-*-*.log")
    end)
end
end
