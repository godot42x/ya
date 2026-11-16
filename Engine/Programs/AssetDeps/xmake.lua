target("ya-deps")
do
    set_kind("binary")
    add_files("Source/*.cpp")
    add_deps("ya-engine", "ya-physics-2d")
    add_packages("cxxopts")
    ya_process_allocator()
end
