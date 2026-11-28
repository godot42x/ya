-- Resource runtime: AssetManager, caches, GPU meshes/models and the
-- engine asset-ref resolver. Depends on core + loader + RHI/GUI; never
-- reaches Scene/ECS/Host/Render3D.
target("ya-resource-runtime")
    set_kind(ya_target_kind())
    ya_std_module("YA_RESOURCE_API")
    add_includedirs("./0_include", { public = true })
    add_files("**.cpp|Core/**.cpp|Loader/**.cpp|Import/**.cpp|STB.cpp")
    -- stb_image implementation lives here (not in the RHI backend) so the
    -- asset-import path can use stbi_* across the DLL boundary. Compiled
    -- separately because the single-header implementation is large.
    add_files("STB.cpp", { unity_ignored = true })
    add_headerfiles("./0_include/**.h", { public = true })
    add_headerfiles("**.h|Core/**.h|Loader/**.h|Import/**.h")
    add_deps("ya-foundation-core", "ya-rhi", "ya-resource-core", { public = true })
    ya_add_rhi_backend_deps()
    add_deps("ya-resource-loader")
    add_packages("glm", "nlohmann_json", { public = true })
    -- AssetTextureHelpers.cpp names the VK_FORMAT numbers a KTX2 file carries.
    -- That is a header dependency, not a Vulkan link: the headers arrive through
    -- ya-rhi's public package closure (which links no loader), so a GL-only
    -- build does not require the Vulkan SDK's libraries here.
    add_packages("stb", "ktx", "cxxopts", "tinygltf")
