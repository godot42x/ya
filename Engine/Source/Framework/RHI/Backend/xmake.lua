-- A backend is a BUILD choice: the option decides whether its sources and the
-- target that constructs its concrete types are in the graph at all. Each
-- backend is its own target and they never mix.

-- Generic backend glue: platform-independent image decode (STB) and the
-- CPU-side pixel builders the builtin textures need, driven through the RHI
-- interfaces. Storage creation and upload live in RHI/Core/ImageResource.h.
target("ya-rhi-backend-common")
    set_kind(ya_target_kind())
    ya_std_module("YA_RHI_BACKEND_API")
    -- The common glue layer's own public root: RHI/Backend/TextureLibrary.h
    -- (BuiltinTextureLibrary) belongs here, not to the Vulkan target that
    -- shares this directory (its ./0_include root used to leak it).
    add_includedirs("./0_include", { public = true })
    add_headerfiles("./0_include/**.h", { public = true })
    -- BuiltinTextureLibrary provides the standard white/black/checkerboard
    -- textures and samplers; it lives with the backend because it decodes and
    -- uploads through the resource factory.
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
        -- Swapchain.cpp names no backend type, so it lives here in every configuration.
        add_files("Swapchain.cpp")
        -- These five CONSTRUCT a backend's concrete types, so they follow whichever
        -- backend has the cases: backend-common keeps them only when no backend is
        -- compiled in at all. A sibling target's headers are not on this target's
        -- include path, so keeping them here while a backend is on would fail to link
        -- on that backend's symbols. (Descriptors joined them when the GL backend
        -- gained a descriptor set: IDescriptorSetLayout::create now names GL types.)
        if not ya_has_opengl_backend() then
            add_files("FrameBuffer.cpp", "RenderPass.cpp", "Render.cpp", "Pipeline.cpp", "DescriptorSet.cpp")
        end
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
        -- Vulkan glue uses the interface-driven image helpers (wrapImageResource
        -- and Texture::from) from the common backend layer; the dependency is
        -- one-way.
        add_deps("ya-rhi-backend-common")
        if ya_has_opengl_backend() then
            -- Dual-backend configure: the GL sources live in this image too (see
            -- ya_rhi_backend_deps): one image owns the factory and IRender's RTTI.
            add_includedirs("./OpenGL", { public = true })
            add_files("OpenGL/OpenGLFormat.cpp", "OpenGL/OpenGLImage.cpp",
                "OpenGL/OpenGLBuffer.cpp", "OpenGL/OpenGLSampler.cpp",
                "OpenGL/OpenGLRenderResourceFactory.cpp", "OpenGL/OpenGLContext.cpp",
                "OpenGL/GLProc.cpp", "OpenGL/GLErrorCheckpoint.cpp",
                "OpenGL/GLState.cpp", "OpenGL/GLPipeline.cpp",
                "OpenGL/GLFrameBuffer.cpp", "OpenGL/GLRenderPass.cpp",
                "OpenGL/GLCommandSink.cpp", "OpenGL/GLDescriptorSet.cpp",
                "OpenGL/GLFrameBufferCache.cpp", "OpenGL/GLSwapchain.cpp",
                "OpenGL/GLRenderSurfaceContext.cpp", "OpenGL/GLRender.cpp")
            add_packages("glad", "libsdl3", { public = true })
            add_defines("GL_SILENCE_DEPRECATION")
        end
        if ya_has_opengl_backend() then
            -- Private: the GL producer is the only caller, and no public header
            -- names this module, so nothing outside this backend needs it on its
            -- include path or its link line.
            add_deps("ya-shader-glslgen")
        end
        add_packages("vulkansdk", "vulkan-memory-allocator", { public = true })
        add_packages("stb")
end

-- OpenGL backend (compatibility-pipeline target: UBOs, no SSBO, no compute).
-- Files are listed explicitly rather than OpenGL/**.cpp so a file the current
-- model does not own cannot slip into the binary. With Vulkan also on, these
-- sources compile into ya-rhi-vulkan instead: the dispatching factory and
-- IRender's RTTI have to sit in one image (see ya_rhi_backend_deps).
if ya_has_opengl_backend() and not ya_has_vulkan_backend() then
    target("ya-rhi-gl")
        set_kind(ya_target_kind())
        ya_std_module("YA_RHI_BACKEND_API")
        add_includedirs("./OpenGL", { public = true })
        add_files("OpenGL/OpenGLFormat.cpp", "OpenGL/OpenGLImage.cpp",
            "OpenGL/OpenGLBuffer.cpp", "OpenGL/OpenGLSampler.cpp",
            "OpenGL/OpenGLRenderResourceFactory.cpp", "OpenGL/OpenGLContext.cpp",
            "OpenGL/GLProc.cpp", "OpenGL/GLErrorCheckpoint.cpp",
            "OpenGL/GLState.cpp", "OpenGL/GLPipeline.cpp",
            "OpenGL/GLFrameBuffer.cpp", "OpenGL/GLRenderPass.cpp",
            "OpenGL/GLCommandSink.cpp", "OpenGL/GLDescriptorSet.cpp",
            "OpenGL/GLFrameBufferCache.cpp", "OpenGL/GLSwapchain.cpp",
            "OpenGL/GLRenderSurfaceContext.cpp", "OpenGL/GLRender.cpp")
        add_headerfiles("OpenGL/OpenGLFormat.h", "OpenGL/OpenGLImage.h",
            "OpenGL/OpenGLBuffer.h", "OpenGL/OpenGLSampler.h",
            "OpenGL/OpenGLRenderResourceFactory.h", "OpenGL/OpenGLContext.h",
            "OpenGL/GLProc.h", "OpenGL/GLUnimplemented.h", "OpenGL/GLErrorCheckpoint.h",
            "OpenGL/GLState.h", "OpenGL/GLPipeline.h", "OpenGL/GLCommandSink.h",
            "OpenGL/GLRender.h", "OpenGL/GLFrameBuffer.h", "OpenGL/GLRenderPass.h",
            "OpenGL/GLShaderDialect.h", "OpenGL/GLDescriptorSet.h",
            "OpenGL/GLFrameBufferCache.h", "OpenGL/GLSwapchain.h",
            "OpenGL/GLRenderSurfaceContext.h")
        add_deps("ya-rhi", { public = true })
        -- The dispatch files compiled here (FrameBuffer.cpp) build the RHI's
        -- texture-compat objects through the interface-driven helpers that live in
        -- the backend-agnostic glue layer. One-way, exactly as ya-rhi-vulkan has it.
        add_deps("ya-rhi-backend-common")
        -- SPIR-V -> GLSL is a GL-only capability: it is that backend's dependency,
        -- not the engine aggregate's, so a Vulkan configure never links it.
        add_deps("ya-shader-glslgen")
        add_packages("glad", { public = true })
        add_packages("libsdl3")
        -- macOS marks every GL entry point deprecated; the backend targets 4.1
        -- core on purpose, so the warnings would be pure noise.
        add_defines("GL_SILENCE_DEPRECATION")
        if not ya_has_vulkan_backend() then
            -- Same rule as ya-rhi-vulkan: the dispatching factories live with the
            -- backend whose cases they contain, so exactly one TU defines each.
            add_files("FrameBuffer.cpp", "RenderPass.cpp", "Render.cpp", "Pipeline.cpp", "DescriptorSet.cpp")
        end
end
