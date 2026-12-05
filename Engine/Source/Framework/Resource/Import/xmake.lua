-- glTF asset importer. It produces prefab-v1 through Scene/Serialization and
-- material-v1 through Resource/Core, so it sits above both and is linked only
-- by tools/editor products, never by YARuntime.
target("ya-resource-import")
    set_kind(ya_target_kind())
    ya_std_module("YA_RESOURCE_IMPORT_API")
    add_includedirs("./0_include", { public = true })
    -- stb_image is a C library with no export macro, so it cannot cross a DLL
    -- boundary; this module compiles the implementation for itself. It is kept
    -- out of the unity batch, where a second include of the header would define
    -- the implementation twice.
    add_files("**.cpp|STB.cpp")
    add_files("STB.cpp", { unity_ignored = true })
    add_headerfiles("./0_include/**.h", { public = true })
    add_headerfiles("**.h")
    add_deps("ya-foundation-core", "ya-resource-core", "ya-resource-loader", { public = true })
    add_deps("ya-scene-serialization", "ya-scene-3d", "ya-render-3d")
    add_deps("ya-resource-runtime")
    add_packages("glm", "nlohmann_json", "tinygltf", "stb", { public = true })
    add_packages("assimp")
