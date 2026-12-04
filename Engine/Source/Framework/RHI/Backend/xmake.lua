-- A backend is a BUILD choice: the option decides whether its sources and the
-- target that constructs its concrete types are in the graph at all. Each
-- backend is its own target and they never mix.
--
-- Each target carries its OWN export macro, because the macro has to resolve per
-- module, not per target graph: its own TUs must see dllexport, and a sibling that
-- includes its headers (ya-rhi-backends does) must see dllimport. Sharing one macro
-- would make every consumer's TU claim to export the other backend's symbols.

-- Generic backend glue: platform-independent image decode (STB) and the
-- CPU-side pixel builders the builtin textures need, driven through the RHI
-- interfaces. Storage creation and upload live in RHI/Core/ImageResource.h.
-- Dispatcher TUs that switch on ERenderAPI live in ya-rhi-backends, not here.
target("ya-rhi-backend-common")
    set_kind(ya_target_kind())
    ya_std_module("YA_RHI_BACKEND_COMMON_API")
    -- The common glue layer's own public root: RHI/Backend/TextureLibrary.h
    -- (BuiltinTextureLibrary) belongs here, not to a concrete backend that
    -- shares this directory.
    add_includedirs("./0_include", { public = true })
    add_headerfiles("./0_include/**.h", { public = true })
    -- BuiltinTextureLibrary provides the standard white/black/checkerboard
    -- textures and samplers; it lives with the backend because it decodes and
    -- uploads through the resource factory.
    add_files("TextureLibrary.cpp")
    add_files("STB.cpp", { unity_ignored = true })
    add_deps("ya-rhi", { public = true })
    -- This layer is backend-agnostic glue: it must not require a backend's SDK.
    add_packages("stb", "ktx")

-- Vulkan backend: only Vulkan's concrete types. The factories that construct
-- those types live in ya-rhi-backends: a dispatcher may only be built by a
-- module that can see every backend it dispatches to.
if ya_has_vulkan_backend() then
    target("ya-rhi-vulkan")
        set_kind(ya_target_kind())
        ya_std_module("YA_RHI_VULKAN_API")
        -- The Vulkan backend's public headers (RHI/Backend/Vulkan/*) belong to
        -- this target, not to the platform-independent backend-common layer.
        add_includedirs("./Vulkan/0_include", { public = true })
        add_headerfiles("./Vulkan/0_include/**.h", { public = true })
        add_files("Vulkan/**.cpp|Vulkan/VulkanMemoryAllocator.cpp")
        add_files("Vulkan/VulkanMemoryAllocator.cpp", { unity_ignored = true })
        add_headerfiles("Vulkan/**.h")
        add_deps("ya-rhi", { public = true })
        -- Vulkan glue uses the interface-driven image helpers (wrapImageResource
        -- and Texture::from) from the common backend layer; the dependency is
        -- one-way.
        add_deps("ya-rhi-backend-common")
        add_packages("vulkansdk", "vulkan-memory-allocator", { public = true })
        add_packages("stb")
end

-- OpenGL backend (compatibility-pipeline target: UBOs, no SSBO, no compute).
-- Files are listed explicitly rather than OpenGL/**.cpp so a file the current
-- model does not own cannot slip into the binary. Always its own target when
-- the option is on -- even alongside Vulkan -- so the Vulkan image never
-- exports GL symbols.
if ya_has_opengl_backend() then
    target("ya-rhi-gl")
        set_kind(ya_target_kind())
        ya_std_module("YA_RHI_GL_API")
        add_includedirs("./OpenGL", { public = true })
        add_files("OpenGL/OpenGLFormat.cpp", "OpenGL/OpenGLImage.cpp",
            "OpenGL/OpenGLBuffer.cpp", "OpenGL/OpenGLSampler.cpp",
            "OpenGL/OpenGLRenderResourceFactory.cpp", "OpenGL/OpenGLContext.cpp",
            "OpenGL/GLProc.cpp", "OpenGL/GLErrorCheckpoint.cpp",
            "OpenGL/GLState.cpp", "OpenGL/GLPipeline.cpp",
            "OpenGL/GLFrameBuffer.cpp", "OpenGL/GLRenderPass.cpp",
            "OpenGL/GLCommandSink.cpp", "OpenGL/GLDescriptorSet.cpp",
            "OpenGL/GLFrameBufferCache.cpp", "OpenGL/GLSwapchain.cpp",
            "OpenGL/GLRenderSurfaceContext.cpp", "OpenGL/GLRender.cpp",
            "OpenGL/GLMemoryLedger.cpp")
        add_headerfiles("OpenGL/OpenGLFormat.h", "OpenGL/OpenGLImage.h",
            "OpenGL/OpenGLBuffer.h", "OpenGL/OpenGLSampler.h",
            "OpenGL/OpenGLRenderResourceFactory.h", "OpenGL/OpenGLContext.h",
            "OpenGL/GLProc.h", "OpenGL/GLUnimplemented.h", "OpenGL/GLErrorCheckpoint.h",
            "OpenGL/GLState.h", "OpenGL/GLPipeline.h", "OpenGL/GLCommandSink.h",
            "OpenGL/GLRender.h", "OpenGL/GLFrameBuffer.h", "OpenGL/GLRenderPass.h",
            "OpenGL/GLShaderDialect.h", "OpenGL/GLDescriptorSet.h",
            "OpenGL/GLFrameBufferCache.h", "OpenGL/GLSwapchain.h",
            "OpenGL/GLRenderSurfaceContext.h", "OpenGL/GLMemoryLedger.h")
        add_deps("ya-rhi", { public = true })
        -- GL framebuffer construction uses the interface-driven helpers that
        -- live in the backend-agnostic glue layer. One-way, exactly as
        -- ya-rhi-vulkan has it.
        add_deps("ya-rhi-backend-common")
        -- SPIR-V -> GLSL is a GL-only capability: it is that backend's dependency,
        -- not the engine aggregate's, so a Vulkan-only configure never links it.
        add_deps("ya-shader-glslgen")
        add_packages("glad", { public = true })
        add_packages("libsdl3")
        -- macOS marks every GL entry point deprecated; the backend targets 4.1
        -- core on purpose, so the warnings would be pure noise.
        add_defines("GL_SILENCE_DEPRECATION")
end

-- Aggregated target: depends on whichever backends this configure compiles,
-- and owns the factories that dispatch across them.
--
-- Why the factory is compiled *here*: the dispatcher TUs contain
-- `#if YA_HAVE_VULKAN_BACKEND` and `#if YA_HAVE_GL_BACKEND` branches. Compiling
-- them inside ya-rhi-vulkan while both macros are 1 constructs GL types in the
-- Vulkan image, so libya-rhi-vulkan exports GL symbols. A dispatcher may only
-- be built by a module that can see every backend it dispatches to.
target("ya-rhi-backends")
    set_kind(ya_target_kind())
    ya_std_module("YA_RHI_BACKEND_API")
    add_files("Render.cpp")
    -- Factories that dispatch across backends, next to Render.cpp for the same
    -- reason: a dispatcher may only be built by a module that can see every
    -- backend it dispatches to.
    add_files("Pipeline.cpp", "DescriptorSet.cpp", "RenderPass.cpp")
    add_files("FrameBuffer.cpp", "Swapchain.cpp")
    add_deps("ya-rhi-backend-common", { public = true })
    -- Same predicate as the backend target's own gate. A dep on a disabled
    -- target is an "unknown target(...)" error, so both have to agree here.
    if ya_has_vulkan_backend() then
        add_deps("ya-rhi-vulkan", { public = true })
    end
    if ya_has_opengl_backend() then
        add_deps("ya-rhi-gl", { public = true })
    end
