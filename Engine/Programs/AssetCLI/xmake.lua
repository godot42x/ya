target("ya-asset")
do
    set_kind("binary")
    add_files("Source/*.cpp")
    -- The engine aggregate, per D3: the scan classifies reflected component
    -- classes, and a class is only known when the module that owns it is loaded.
    -- Linking a narrower closure would make every scene component look
    -- unregistered, which is a wrong answer, not a smaller one.
    -- The engine aggregate does not re-export the script backend (it is opt-in),
    -- but the tool must recognise .lua as an asset type to give it an identity.
    add_deps("ya-engine", "ya-physics-2d", "ya-resource-import", "ya-script-lua")
    add_packages("cxxopts")
    ya_process_allocator()
end
