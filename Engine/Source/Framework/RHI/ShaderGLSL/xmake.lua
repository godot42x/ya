-- GLSL text generation: SPIR-V in, GLSL out.
--
-- This is the one place the engine turns SPIR-V into GLSL text, so the runtime
-- translator (GL backend) and the offline compatible-pipeline bake share it
-- rather than each carrying its own copy of the transforms. It deliberately
-- does NOT link the GL backend or Slang: its input is already-compiled SPIR-V
-- and its only third-party dependency is spirv-cross' GLSL backend.
target("ya-shader-glslgen")
    set_kind(ya_target_kind())
    ya_std_module("YA_SHADER_GLSLGEN_API")
    add_includedirs("./0_include", { public = true })
    add_files("*.cpp")
    add_headerfiles("./0_include/**.h", { public = true })
    add_deps("ya-rhi", { public = true })
    -- CompilerGLSL plus the util helpers (interface-variable rename, combined
    -- sampler binding inheritance). The reflection libs come through ya-rhi
    -- publicly; the GLSL backend does not, so it is named here.
    add_packages("vulkansdk", {
        links = { "spirv-cross-glsl", "spirv-cross-core", "spirv-cross-util" }
    })
