target("ya-game-editor")
    set_kind(ya_target_kind())
    ya_std_module("YA_GAME_EDITOR_API")
    add_includedirs("./0_include", { public = true })
    add_headerfiles("./0_include/**.h", { public = true })
    add_headerfiles("**.h")
    add_files("**.cpp")
    add_deps("ya-resource-import")
    add_deps("ya-gui-tooling", { public = true })
    if get_config("ya_linkage") == "monolith" then
        -- Loaded by the runtime host; engine symbols resolve from the host
        -- exe (single engine instance) instead of embedding static libs.
        add_deps("ya-engine", { links = false })
        add_deps("ya-game-runtime", { links = false })
        add_shflags("-undefined", "dynamic_lookup", { force = true })
    else
        add_deps("ya-engine")
        -- The editor is an IModule of the App, so the runtime shell is a
        -- direct dependency of it, not something the engine aggregate lends.
        add_deps("ya-game-runtime")
        add_links("ya-engine")
    end
    if is_plat("windows") then
        add_cxxflags("/bigobj")
    end
