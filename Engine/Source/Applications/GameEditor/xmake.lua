target("ya-game-editor")
    set_kind(ya_target_kind())
    ya_std_module("YA_GAME_EDITOR_API")
    add_includedirs("./0_include", { public = true })
    add_headerfiles("./0_include/**.h", { public = true })
    add_headerfiles("**.h")
    add_files("**.cpp")
    add_deps("ya-resource-import")
    add_deps("ya-gui-tooling", { public = true })
    -- EditorListRows.h includes Audio/AudioAssetRef.h and compares type_index_v<AudioAssetRef>
    -- in an inline function, so the include path and the type are part of this target's public
    -- surface. It compiled before without the dep only because ya-game-runtime re-exported them:
    -- an undeclared dependency that works by accident is one aggregate re-order away from a
    -- build failure in a checkout nobody changed.
    add_deps("ya-audio", { public = true })
    -- EditorFilePicker.h names the Lua script type in its inline request builders
    -- (the picker filter is the type's extension list), so the Lua module's public
    -- include root is part of this target's public surface too. The scene/UI
    -- document/material roots already reach the editor through ya-gui-tooling and
    -- ya-engine; the script module was only a runtime dependency until now.
    add_deps("ya-script-lua", { public = true })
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
