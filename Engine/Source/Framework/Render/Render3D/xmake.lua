target("ya-render-3d")
    set_kind(ya_target_kind())
    ya_std_module("YA_RENDER_3D_API")
    add_includedirs("./0_include", { public = true })
    add_files("**.cpp")
    add_headerfiles("./0_include/**.h", { public = true })
    add_headerfiles("**.h")
    -- Render3D public headers consume the generated Slang shader-interface
    -- headers; the header roots are propagated to consumers as public include
    -- dirs, scoped to this module only. Generated/0_include is where the render-3d
    -- and gui groups put .slang.h/.material.h; Generated/0_include/Common is the
    -- shared group. Machine products (meta/) are never on an include path.
    add_includedirs(path.join(os.projectdir(), "Engine/Shader/Slang/Generated/0_include"), { public = true })
    add_includedirs(path.join(os.projectdir(), "Engine/Shader/Slang/Generated/0_include/Common"), { public = true })
    add_deps(
        "ya-render-resources",
        "ya-resource-core", "ya-resource-loader", "ya-resource-runtime",
        "ya-render-graph", "ya-scene-2d",
        { public = true })
    add_deps("ya-ecs-core", "ya-ecs-systems", "ya-render-2d")
    -- The runtime builds its own ShaderStorage, and that storage compiles Slang source.
    add_deps("ya-shader-slang")
    -- Implementation-only deps: scene data/lifecycle and the backend builtin.
    -- ya-render-2d is the low-level 2D batcher whose GPU resources are
    -- device-lifetime managed by RenderPipelineController (see its init/shutdown);
    -- it is a Framework/Render neighbor, not the GUI framework.
    -- texture library (GUI resources/compose are already public above: render-3d
    -- public headers expose them). No ya-physics: the physics collision debug
    -- draw is an ECS-to-render bridge and lives in ya-render-ecs-adapters.
    ya_add_rhi_backend_deps()
    add_deps("ya-scene-3d", "ya-scene-core", "ya-scene-runtime")
    add_packages("glm", "entt", "nlohmann_json", { public = true })
    -- No Vulkan packages: this module reaches the GPU through the RHI, and a
    -- GL-only configure must not carry a loader it cannot use.
    add_packages("cxxopts", "glad", "lua", "quickjs-ng", "stb")
    if is_plat("windows") then
        add_cxxflags("/bigobj")
    end
