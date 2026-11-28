target("ya-game-runtime")
    set_kind(ya_target_kind())
    ya_std_module("YA_GAME_RUNTIME_API")
    add_includedirs("./0_include", { public = true })
    add_files("**.cpp")
    add_headerfiles("./0_include/**.h", { public = true })
    add_headerfiles("**.h")
    add_deps("ya-gui-host")
    -- AppOptions.h publicly exposes shared control-plane CLI parsing helpers,
    -- so runtime consumers must see ya-app-control directly instead of only
    -- via transitive host dependencies.
    add_deps("ya-app-control", { public = true })
    -- App.h publicly exposes IModule (addModule), so the module-system target
    -- is a public dependency of the runtime shell.
    add_deps("ya-module-manager", { public = true })
    add_deps("ya-render-3d", { public = true })
    -- Host drives GUI fonts directly; Game UI lives in the widgets module.
    add_deps("ya-render-resources", "ya-gui-widgets")
    -- Host binds the scene lifecycle sink and drives Scene/SceneManager from
    -- its own TUs; public headers only forward-declare scene types.
    add_deps("ya-scene-core", "ya-scene-runtime")
    -- Host composes the render ECS adapters (linkage rules).
    add_deps("ya-render-ecs-adapters")
    -- Gameplay audio: the host opens the device at startup and exposes
    -- `audio.*` to scripts. The audio interface is script-neutral.
    add_deps("ya-audio")
    -- 2D physics for the top-down gameplay line (Box2D); the host owns the
    -- system and exposes `physics2D.*` to scripts.
    add_deps("ya-physics-2d")
    -- The executable is what links a concrete backend, so its creation entry
    -- points (IRender::create) exist in the shipped binary. Only a dependency
    -- when this configure compiles that backend.
    ya_add_rhi_backend_deps()
    -- GameplayLua / LuaWidget* use the sol-free Script/Lua entry points
    -- (LuaBackend.h, ScriptInstanceOps.h); sol2/lua stay inside ya-script-lua.
    add_deps("ya-script-lua")
    add_packages("glm", "nlohmann_json", "cxxopts", { public = true })
    -- The backend target brings its own SDK package; the runtime names only
    -- what it uses itself.
    add_packages("glad", "quickjs-ng", "stb")
