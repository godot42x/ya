-- GUI compose: viewport/UI compose pass. Only needed when render-target
-- composition is used.
target("ya-gui-compose")
    set_kind(ya_target_kind())
    -- Its own export macro, not YA_GUI_API: ya-gui-widgets carries that one and
    -- publishes it as interface, so a second target using it compiled with
    -- "=EXPORT_BUILD" followed by "=EXPORT_IMPORT" and every class here became
    -- dllimport -- the DLL exported no symbols at all and LINK could not open
    -- its import library. One macro, one owning target.
    ya_std_module("YA_GUI_COMPOSE_API")
    add_includedirs("./0_include", { public = true })
    add_files("*.cpp")
    add_headerfiles("./0_include/**.h", { public = true })
    add_deps("ya-foundation-core", "ya-rhi", { public = true })
    add_deps("ya-gui-widgets", "ya-render-2d", "ya-render-resources")
    ya_add_rhi_backend_deps()
    add_packages("glm", { public = true })
