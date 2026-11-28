-- A backend is a BUILD choice: the option decides whether its sources and the
-- target that constructs its concrete types are in the graph at all. The
-- OpenGL sources in ./OpenGL are kept for reference and have no target, so
-- asking for that backend is refused here instead of producing a build whose
-- device can never be created.
-- Refused from a target script, not at project load: the load scope does not
-- expose raise(), and a configure that cannot be honoured has to fail instead of
-- quietly building a renderer-less binary.
if ya_has_opengl_backend() then
    target("ya-rhi")
        on_config(function(target)
            raise("--ya_opengl=on has nothing to compile: Engine/Source/Framework/RHI/Backend/OpenGL "
                .. "is reference source only, and Vulkan is the only backend target in this tree")
        end)
end

-- Generic backend glue: platform-independent texture decode/upload helpers
-- (Texture::fromMemory/fromData/createCubeMap/...) driven through the RHI
-- interfaces, plus the STB single-header implementation they use.
target("ya-rhi-backend-common")
    set_kind(ya_target_kind())
    ya_std_module("YA_RHI_BACKEND_API")
    -- The common glue layer's own public root: RHI/Backend/TextureLibrary.h
    -- (BuiltinTextureLibrary) belongs here, not to the Vulkan target that
    -- shares this directory (its ./0_include root used to leak it).
    add_includedirs("./0_include", { public = true })
    add_headerfiles("./0_include/**.h", { public = true })
    -- BuiltinTextureLibrary provides the standard white/black/checkerboard
    -- textures and samplers; it lives with the backend because it builds
    -- them through Texture::fromData (resource-factory driven).
    add_files("Texture.cpp", "TextureLibrary.cpp")
    add_files("STB.cpp", { unity_ignored = true })
    add_deps("ya-rhi", { public = true })
    add_packages("vulkansdk", "stb", "ktx")
    if not ya_has_vulkan_backend() then
        -- The platform-dispatching factories (IRender::create,
        -- IRenderPass::create, IDescriptorSetLayout::create, ...) are not a
        -- backend: they switch on ERenderAPI and only their Vulkan case needs
        -- a concrete type. With no backend compiled in they are compiled HERE,
        -- where they report "no backend compiled in" instead of the symbol
        -- being missing. Exactly one definition per configuration, as with the
        -- stack-trace models.
        add_files("Render.cpp", "FrameBuffer.cpp", "Pipeline.cpp", "RenderPass.cpp",
            "Swapchain.cpp", "DescriptorSet.cpp")
    end

-- Vulkan backend: the active development backend (Vulkan + VMA). OpenGL
-- sources stay in-tree under OpenGL/ for historical reference but are not
-- built and never mix with the Vulkan target. The dispatch files above also
-- belong to this target while Vulkan is on, because the factory entry points
-- construct its concrete types; with no backend they are compiled by
-- ya-rhi-backend-common instead (one definition per configuration).
if ya_has_vulkan_backend() then
    target("ya-rhi-vulkan")
        set_kind(ya_target_kind())
        ya_std_module("YA_RHI_BACKEND_API")
        -- The Vulkan backend's public headers (RHI/Backend/Vulkan/*) belong to
        -- this target, not to the platform-independent backend-common layer.
        add_includedirs("./Vulkan/0_include", { public = true })
        add_headerfiles("./Vulkan/0_include/**.h", { public = true })
        add_files("Render.cpp", "FrameBuffer.cpp", "RenderPass.cpp", "Swapchain.cpp")
        add_files("DescriptorSet.cpp", "Pipeline.cpp")
        add_files("Vulkan/**.cpp|Vulkan/VulkanMemoryAllocator.cpp")
        add_files("Vulkan/VulkanMemoryAllocator.cpp", { unity_ignored = true })
        add_headerfiles("Vulkan/**.h")
        add_deps("ya-rhi", { public = true })
        -- Vulkan glue uses the interface-driven texture helpers (Texture::wrap)
        -- from the common backend layer; the dependency is one-way.
        add_deps("ya-rhi-backend-common")
        add_packages("vulkansdk", "vulkan-memory-allocator", { public = true })
        add_packages("stb")
end
