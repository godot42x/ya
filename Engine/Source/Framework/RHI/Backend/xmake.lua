-- A backend is a BUILD choice: the option decides whether its sources and the
-- target that constructs its concrete types are in the graph at all. Each
-- backend is its own target and they never mix.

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
    -- This layer is backend-agnostic glue: it must not require a backend's SDK.
    add_packages("stb", "ktx")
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

-- OpenGL backend. The sources under ./OpenGL were written against an older
-- IRender (begin/end + a renderer-owned swapchain) and an older command model,
-- so only the resource layer is built here; the device/context/presentation and
-- the command sink are separate steps of .agent/plan/opengl-backend/plan.md and
-- join this target when they land. Listing the files explicitly (rather than
-- OpenGL/**.cpp) is what keeps the reference sources out of the binary.
if ya_has_opengl_backend() then
    target("ya-rhi-gl")
        set_kind(ya_target_kind())
        ya_std_module("YA_RHI_BACKEND_API")
        add_includedirs("./OpenGL", { public = true })
        add_files("OpenGL/OpenGLFormat.cpp", "OpenGL/OpenGLImage.cpp",
            "OpenGL/OpenGLBuffer.cpp", "OpenGL/OpenGLSampler.cpp",
            "OpenGL/OpenGLRenderResourceFactory.cpp", "OpenGL/OpenGLContext.cpp")
        add_headerfiles("OpenGL/OpenGLFormat.h", "OpenGL/OpenGLImage.h",
            "OpenGL/OpenGLBuffer.h", "OpenGL/OpenGLSampler.h",
            "OpenGL/OpenGLRenderResourceFactory.h", "OpenGL/OpenGLContext.h")
        add_deps("ya-rhi", { public = true })
        add_packages("glad", { public = true })
        add_packages("libsdl3")
        -- macOS marks every GL entry point deprecated; the backend targets 4.1
        -- core on purpose, so the warnings would be pure noise.
        add_defines("GL_SILENCE_DEPRECATION")
end
