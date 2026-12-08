add_requires("gtest")

-- `xmake test` (and `make test`): build and run the windowless `test` group,
-- the routine sweep. Groups resolve through set_group on every test target;
-- target order is xmake's, and the sweep stops at the first red target, so a
-- failure means "fix and re-run" rather than "here is the full report".
-- `xmake test-windowed` is the same sweep for the `test-windowed` group --
-- suites that create real OS windows and are run deliberately.
task("test")
do
    set_menu {
        usage = "xmake test",
        options = {
            { nil, "rule", "v", "debug", "the rule to config build mode " }
        }
    }
    on_run(function()
        os.exec("xmake b -g test")
        os.exec("xmake r -g test")
    end)
end

task("test-windowed")
do
    set_menu {
        usage = "xmake test-windowed",
        options = {
            { nil, "rule", "v", "debug", "the rule to config build mode " }
        }
    }
    on_run(function()
        -- Build the group (filtered), then run the gate BY TARGET: "xmake r -g"
        -- builds every default target first, so a broken scratch prototype under
        -- ./test/ takes the windowed gate down with it even though it is not part
        -- of the gate.
        os.exec("xmake b -g test-windowed")
        os.exec("xmake r ya-windowed-test")
    end)
end

-- Present gate: it acquires and presents onto real swapchains, so it needs the
-- compositor to actually scan out. Run directly only when the desktop is yours;
-- otherwise go through Script/agent/ya_windowed_tests.py --group present, which
-- takes the global desktop lock and posts the before/after notices.
task("test-windowed-present")
do
    set_menu {
        usage = "xmake test-windowed-present",
        options = {
            { nil, "rule", "v", "debug", "the rule to config build mode " }
        }
    }
    on_run(function()
        -- Same shape as test-windowed: build the group, run the gate by target.
        os.exec("xmake b -g test-windowed-present")
        os.exec("xmake r ya-windowed-present-test")
    end)
end

-- Test sources are collected by DIRECTORY, one directory per gate, so a new
-- test file joins its gate the moment it lands in the right folder -- no edit
-- here, no per-file bookkeeping. Layout contract:
--
--   Source/Support/     shared runner (gtest main) -- every target batches it
--   Source/Integration/ full-engine tests -- reached through the `**.cpp` glob
--                       below, so they only ever run in `ya-testing`
--   Source/<Gate>/      minimal-closure regression suites; the gate name is the
--                       linkage promise the target enforces (see add_deps)
--   Source/Windowed/    suites that create real OS windows -- the one gate
--                       named by a runtime side effect instead of a linkage
--                       closure. Excluded from ya-testing (`del_files`) and
--                       compiled only into ya-windowed-test, so the routine
--                       sweep never opens a window; run it through
--                       `xmake test-windowed`.
--   Source/WindowedPresent/
--                       the subset of windowed suites that PRESENTS: acquire/
--                       submit/present loops, resize soak, minimize/restore.
--                       A present on a window the compositor is not servicing
--                       blocks in vkQueuePresentKHR, so this directory is its
--                       own gate (`xmake test-windowed-present`, attended
--                       desktop) and is excluded from both ya-testing and
--                       ya-windowed-test.
--
-- A directory glob selects whole suites, never individual cases. Picking a
-- single file out of a suite directory again means the file sits in the wrong
-- folder: move it instead of naming it.
function ya_test_sources(...)
    -- Support/ headers are addressed by name from every suite directory.
    add_includedirs("./Source/Support")
    for _, dir in ipairs({ ... }) do
        add_files("./Source/" .. dir .. "/*.cpp")
    end
end

-- Engine test runner + module fixture depend on the full engine aggregate,
-- so they are engine-profile only. The GUI tests after this block (closure,
-- widgets, declarative contract, headless host) stay in the gui profile.
if get_config("ya_profile") ~= "gui" then
    target("ya-module-fixture")
    do
        set_kind("shared")
        add_files("./Fixture/*.cpp")
        add_deps("ya-engine")
    end

    target("ya-testing")
    do
        set_kind("binary")
        set_group("test")
        add_files("./Source/**.cpp")
        -- Windowed suites create real OS windows (dock bounce, focus grabs);
        -- they run deliberately through the `test-windowed` group, not in the
        -- routine windowless sweep.
        remove_files("./Source/Windowed/*.cpp")
        remove_files("./Source/WindowedPresent/*.cpp")
        -- Backend-specific smoke lives in its own target (ya-rhi-vulkan-smoke),
        -- which only exists in a configure that compiles that backend.
        remove_files("./Source/RhiVulkan/*.cpp")
        -- The GLSL generator has its own minimal-closure target
        -- (ya-shader-glslgen-test); it does not belong in the aggregate either.
        remove_files("./Source/ShaderGlslGen/*.cpp")
        add_includedirs("./Source/Support")

        add_deps("ya-engine", "ya-module-fixture", "ya-game-editor", "ya-resource-import", "ya-render-3d")
        -- The engine tests drive the App shell directly.
        add_deps("ya-game-runtime")
        -- Physics2D tests include the module's public header directly; the
        -- runtime's dependency on it is private, so name it here too.
        add_deps("ya-physics-2d")
        add_deps("ya-script-lua")
        -- The shared runner (Support/TestEntry.cpp) installs the script
        -- backends only where the script line is linked: this define names
        -- that linkage promise, so the closure gates compile the same main
        -- without reaching the script includes they do not have.
        add_defines("YA_TEST_RUNNER_INSTALLS_SCRIPT_BACKENDS")
        add_packages("gtest")
        add_packages("quickjs-ng")
        add_packages("asio")

        if is_plat("windows") then
            -- /utf-8
            add_cxxflags("/utf-8")
        end
    end

    -- Minimal closure targets: fast per-module regression gates.
    target("ya-ecs-core-test")
    do
        set_kind("binary")
        set_group("test")
        ya_test_sources("Support", "EcCore")
        add_deps("ya-ecs-core")
        add_packages("gtest")
    end

    target("ya-resource-core-test")
    do
        set_kind("binary")
        set_group("test")
        ya_test_sources("Support", "ResourceCore")
        -- AssetRegistryTest exercises the real engine resolver, which lives in
        -- the runtime target; without it the test asserts a null resolver.
        add_deps("ya-resource-core", "ya-foundation-core", "ya-resource-runtime")
        add_packages("gtest")
    end

    target("ya-render-3d-test")
    do
        set_kind("binary")
        set_group("test")
        ya_test_sources("Support", "Render3D")
        -- Plan tests declare real Scenes: a Scene handle, not an invented id, is
        -- what a view declaration carries.
        add_deps("ya-render-3d", "ya-render-graph", "ya-foundation-core", "ya-scene-core")
        add_packages("gtest")
    end

    -- Render2D closure test: the 2D batching/clip layer moved out of the GUI
    -- framework (see commit 9c24c071), so its regression guards live in the
    -- render line, not the GUI closure.
    target("ya-render-2d-test")
    do
        set_kind("binary")
        set_group("test")
        ya_test_sources("Support", "Render2D")
        add_deps("ya-render-2d")
        add_packages("gtest")
    end

    -- Resource-runtime closure: links ONLY the resource line
    -- (foundation + RHI + backend + resource core/loader/runtime). Fails to
    -- link if resource code reaches ECS/Scene/Render3D/Host again.
    target("ya-resource-runtime-closure-test")
    do
        set_kind("binary")
        set_group("test")
        ya_test_sources("Support", "ResourceRuntime")
        add_deps("ya-resource-runtime")
        add_packages("gtest")
    end

    -- Audio closure: links ONLY the audio module. The asset type the module owns
    -- (AudioAssetRef: name, extensions, resource type) has to be declared and
    -- registered by the module itself -- if it only appeared because an editor or
    -- runtime target pulled it in, this gate would not see it.
    target("ya-audio-test")
    do
        set_kind("binary")
        set_group("test")
        ya_test_sources("Support", "Audio")
        add_deps("ya-audio")
        add_packages("gtest")
    end

    -- Script closure: links ONLY the Lua module. The asset type the module owns
    -- (LuaScriptAssetRef: name, extensions, ref type) has to be declared and
    -- registered by the module itself -- if .lua only became a type because an
    -- editor or runtime target pulled it in, this gate would not see it.
    target("ya-script-lua-test")
    do
        set_kind("binary")
        set_group("test")
        ya_test_sources("Support", "ScriptLua")
        add_deps("ya-script-lua")
        add_defines("YA_TEST_RUNNER_INSTALLS_SCRIPT_BACKENDS")
        add_packages("gtest")
    end

    -- GLSL generator closure: links ONLY the generator (RHI + spirv-cross' GLSL
    -- backend). It must not need the GL backend, a device, or Slang at run time
    -- -- the fixtures are already-compiled SPIR-V, which is exactly the runtime's
    -- input. They are generated before this target compiles, not committed.
    rule("ya.test.spirv_fixtures")
        on_prepare(function(target)
            import("lib.detect.find_tool")
            local uv = find_tool("uv")
            if not uv then
                raise("uv not found for SPIR-V fixture generation; install uv and run ./ya setup")
            end
            local project = os.projectdir()
            local script = path.join(project, "Engine/Test/Source/ShaderGlslGen/fixtures/regen_spirv.py")
            local out = path.join(project, "build/generated/ShaderGlslGen")
            os.vrunv(uv.program, {
                "run", "--frozen", "--offline", "--no-python-downloads",
                "--project", project, "python", script, "--out", out,
            })
        end)

    target("ya-shader-glslgen-test")
    do
        set_kind("binary")
        set_group("test")
        ya_test_sources("Support", "ShaderGlslGen")
        add_includedirs(path.join(os.projectdir(), "build/generated/ShaderGlslGen"))
        add_rules("ya.test.spirv_fixtures")
        add_deps("ya-shader-glslgen")
        add_packages("gtest")
    end

    -- Vulkan backend build/link closure: proves ya-rhi-vulkan is
    -- independently consumable without GUI/Render3D/Host. There is nothing to
    -- prove when this configure does not compile that backend.
    if ya_has_vulkan_backend() then
        target("ya-rhi-vulkan-smoke")
        do
            set_kind("binary")
            set_group("test")
            ya_test_sources("Support", "RhiVulkan")
            add_deps("ya-rhi-vulkan")
            add_packages("gtest")
        end
    end

    -- The windowed gates: suites that create real OS windows (dock bounce, focus
    -- grabs) plus the Vulkan backend and SDL the surface suites drive.
    --
    -- They share one closure, declared through one helper, because a gate that
    -- drifted from its sibling would fail to link for reasons that have nothing
    -- to do with its suites. The one difference is set_group, and that difference
    -- is the gate's contract with the desktop:
    --
    --   test-windowed          a window must exist. Creating, resizing and
    --                          destroying it is local; nothing waits for the
    --                          compositor, so it is safe to run unattended (it
    --                          still bounces the dock, hence the notice).
    --   test-windowed-present  the desktop must actually scan out: acquire/
    --                          submit/present loops, resize soak, minimize/
    --                          restore. A present nobody services blocks in
    --                          vkQueuePresentKHR, so this gate never joins the
    --                          routine sweep or the unattended windowed sweep.
    function ya_windowed_gate(name, dir, group)
        target(name)
        do
            set_kind("binary")
            set_group(group)
            ya_test_sources("Support", dir)
            add_deps("ya-engine", "ya-module-fixture", "ya-game-editor")
            add_deps("ya-game-runtime")
            add_deps("ya-script-lua")
            ya_add_rhi_backend_deps()
            add_defines("YA_TEST_RUNNER_INSTALLS_SCRIPT_BACKENDS")
            add_packages("gtest")
            add_packages("quickjs-ng")
            add_packages("asio")
            add_packages("libsdl3")

            if is_plat("windows") then
                add_cxxflags("/utf-8")
            end
        end
    end

    ya_windowed_gate("ya-windowed-test", "Windowed", "test-windowed")
    ya_windowed_gate("ya-windowed-present-test", "WindowedPresent", "test-windowed-present")
end

-- GUI closure test: links ONLY the GUI framework closure
-- (foundation + RHI + backend + gui-runtime). It is the regression guard for
-- the "pure GUI host" product line: if GUI code ever reaches into
-- resource / ecs / render-3d / physics / host / editor again, this target
-- fails to link.
target("ya-gui-closure-test")
do
    set_kind("binary")
    set_group("test")
    ya_test_sources("Support", "GuiDeclarative", "GuiWidgets", "GuiFramework")

    add_deps("ya-gui-framework")
    -- This target also covers AppKernelTest, which drives the windowless main
    -- chain directly. The kernel is not part of the GUI library, so it is
    -- named here rather than inherited from the aggregate.
    add_deps("ya-app-kernel")
    add_packages("gtest")

    if is_plat("windows") then
        add_cxxflags("/utf-8")
    end
end

-- WidgetTree closure test: links ONLY ya-gui-widgets (foundation + the GUI
-- draw2d/resources deps come in transitively). Proves the Game UI visual
-- tree has no Scene/ECS/Render3D/Host dependency and no direct RHI headers.
target("ya-gui-widgets-test")
do
    set_kind("binary")
    set_group("test")
    ya_test_sources("Support", "GuiDeclarative", "GuiWidgets")

    add_deps("ya-gui-widgets", "ya-render-resources")
    add_packages("gtest")

    if is_plat("windows") then
        add_cxxflags("/utf-8")
    end
end

-- Phase -1A contract gate: keeps the declarative UI prerequisites isolated
-- from legacy widget tests while the retained framework is being migrated.
target("ya-gui-declarative-contract-test")
do
    set_kind("binary")
    set_group("test")
    ya_test_sources("Support", "GuiDeclarative")
    add_deps("ya-gui-widgets", "ya-render-resources")
    add_packages("gtest")

    if is_plat("windows") then
        add_cxxflags("/utf-8")
    end
end

-- Headless GUI host regression: exercises AppKernel -> delegate -> WidgetTree
-- -> immutable snapshot without creating SDL/Vulkan presentation resources.
target("ya-gui-headless-host-test")
do
    set_kind("binary")
    set_group("test")
    ya_test_sources("Support", "GuiHost")

    add_deps("ya-gui-host")
    add_packages("gtest")

    if is_plat("windows") then
        add_cxxflags("/utf-8")
    end
end
