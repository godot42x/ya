-- RHI module: interface + platform-independent implementation only. The
-- concrete backends live in their own targets under Backend/ (see
-- ./Backend/xmake.lua) and are never collected through a parent exclusion
-- glob. Generated shader headers (Common.Limits.*, Sprite2D.*, ...) are
-- public include inputs consumed through RenderDefines.h; the paths are
-- derived from this file's directory (Engine/Source/Framework/RHI).
target("ya-rhi")
    set_kind(ya_target_kind())
    ya_std_module("YA_RHI_API")
    -- Which concrete backends this build contains. Declared once, here, and
    -- public: every module above the RHI answers "does the concrete type exist?"
    -- from these macros instead of from its dependency list, so no module can
    -- disagree with the configure. 0 is stated rather than left undefined so
    -- `#if YA_HAVE_*_BACKEND` never depends on -Wundef semantics.
    add_defines(
        (ya_has_vulkan_backend() and "YA_HAVE_VULKAN_BACKEND=1" or "YA_HAVE_VULKAN_BACKEND=0"),
        (ya_has_opengl_backend() and "YA_HAVE_GL_BACKEND=1" or "YA_HAVE_GL_BACKEND=0"),
        { public = true })
    add_includedirs("./0_include", { public = true })
    -- Only the shared shader-common generated headers (Common.*.slang.h) are
    -- public interface of the RHI; they live under Generated/0_include/Common so
    -- the machine products beside them (meta/) are unreachable from a compiler
    -- include root. The render-3d group is propagated by its own consumers.
    add_includedirs(path.join(os.scriptdir(), "../../../Shader/Slang/Generated/0_include/Common"), { public = true })
    add_files("Core/**.cpp")
    add_files("Shader/**.cpp")
    add_files("RenderDefines.cpp", "Shader.cpp", "NativeWindow.cpp", "IRender.cpp")
    add_headerfiles("./0_include/**.h", { public = true })
    add_deps("ya-foundation-core", "utility.cc", { public = true })
    add_packages("glm", "entt", { public = true })
    -- The reflection API is real interface: RHI/Shader.h includes spirv-cross
    -- headers, so those links stay public. The loader ("vulkan") is not: no
    -- public RHI header includes vulkan.h, so only the backend that speaks
    -- Vulkan links it. Without this split every backend, OpenGL included,
    -- inherited a Vulkan dependency it can never use.
    add_packages("vulkansdk", {
        public = true,
        -- No slang: the compiler lives in ya-shader-slang. What stays here is reflection,
        -- which is part of the RHI's own contract (a resource description comes from SPIR-V).
        -- Only the loader is a backend's own business.
        links  = { "spirv-cross-core", "spirv-cross-util", "spirv-cross-reflect" }
    })
    add_packages("libsdl3")
    -- Regenerates Engine/Shader/*/Generated when shader sources change.
    add_rules("ya.shader.codegen")

includes("./Backend/xmake.lua")
