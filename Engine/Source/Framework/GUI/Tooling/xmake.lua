target("ya-gui-tooling")
    set_kind(ya_target_kind())
    -- Its own export macro for the same reason ya-gui-compose has one: YA_GUI_API is
    -- ya-gui-widgets', and sharing it made this DLL's declarations resolve to
    -- dllimport, leaving the library with no exports.
    ya_std_module("YA_GUI_TOOLING_API")
    add_includedirs("./0_include", { public = true })
    add_files("Workbench/*.cpp")
    add_headerfiles("./0_include/**.h", { public = true })
    add_deps("ya-gui-widgets", { public = true })
    add_packages("glm", { public = true })
