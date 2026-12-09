-- GUI host: standalone native GUI app lifecycle for GUI-only binaries.
-- Owns the native window / event source / presentation target / frame loop
-- glue that sits above the AppKernel loop and the GUI runtime modules. This is
-- the single GUI window/bootstrap/host owner (AppRuntime + GUI/App merged);
-- it must never depend on Scene/ECS/Render3D/Product Host/Editor.
target("ya-gui-host")
    set_kind(ya_target_kind())
    -- Its own export macro. YA_GUI_API belongs to ya-gui-widgets, which publishes it
    -- as interface; a second target reusing it compiled with "=EXPORT_BUILD" followed
    -- by "=EXPORT_IMPORT", so every class in this DLL became dllimport and the
    -- library exported nothing. One macro, one owning target.
    ya_std_module("YA_GUI_HOST_API")
    add_includedirs("./0_include", { public = true })
    add_files("**.cpp")
    add_headerfiles("./0_include/**.h", { public = true })
    add_headerfiles("**.h")
    add_deps("ya-foundation-core", "ya-rhi", "ya-app-kernel", "ya-app-control", { public = true })
    add_deps("ya-render-resources", "ya-render-2d", "ya-gui-widgets", "ya-gui-compose", { public = true })
    -- The host compiles the GUI shaders itself, so it is one of the few consumers that needs the
    -- Slang compiler target rather than only the RHI's processor interface.
    add_deps("ya-shader-slang")
    ya_add_rhi_backend_deps()
    add_packages("stb")
    add_packages("libsdl3")
    add_packages("glm", { public = true })
    if is_plat("macosx") then
        add_files("Window/GUIWindowChromeCocoa.mm")
        add_files("Window/GUIApplicationMenuCocoa.mm")
        add_frameworks("AppKit")
        add_mxxflags("-fobjc-arc")
    end
