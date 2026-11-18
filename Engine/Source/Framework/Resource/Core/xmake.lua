-- Resource core: asset descriptors, handles, metadata and imported-data
-- contracts. Pure Core dependency (no RHI/GUI/loader); the concrete ref
-- resolvers and caches live in ya-resource-runtime.
target("ya-resource-core")
    set_kind(ya_target_kind())
    ya_std_module("YA_RESOURCE_CORE_API")
    add_includedirs("./0_include", { public = true })
    -- Generated authoring params are the document schema shared by the asset
    -- CLI and Render3D; they contain no GPU UBO and pull in no render module.
    add_includedirs(path.join(os.projectdir(), "Engine/Shader/Slang/Generated/0_include"), { public = true })
    add_files("**.cpp")
    add_headerfiles("./0_include/**.h", { public = true })
    add_headerfiles("**.h")
    add_deps("ya-foundation-core", { public = true })
    add_packages("glm", "nlohmann_json", { public = true })
