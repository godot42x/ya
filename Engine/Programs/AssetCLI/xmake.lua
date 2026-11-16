target("ya-asset")
do
    set_kind("binary")
    add_files("Source/*.cpp")
    -- The engine aggregate, per D3: the scan classifies reflected component
    -- classes, and a class is only known when the module that owns it is loaded.
    -- Linking a narrower closure would make every scene component look
    -- unregistered, which is a wrong answer, not a smaller one.
    add_deps("ya-engine", "ya-physics-2d", "ya-resource-import")
    add_packages("cxxopts")
    ya_process_allocator()
end
