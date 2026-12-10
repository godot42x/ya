-- The Slang compiler, as a target of its own.
--
-- ya-rhi defines what a shader processor IS (IShaderProcessor) and ships a cache-only one, so
-- the portable layer never links a compiler. Everything that actually compiles Slang source lives
-- here, and only callers that need to compile at runtime depend on it: a packaged run that ships
-- the on-disk cache does not link Slang at all.
target("ya-shader-slang")
    set_kind(ya_target_kind())
    ya_std_module("YA_SHADER_SLANG_API")
    add_includedirs("./0_include", { public = true })
    add_files("*.cpp")
    add_headerfiles("./0_include/**.h", { public = true })
    add_deps("ya-rhi", { public = true })
    -- slang only: the reflection side arrives through ya-rhi.
    add_packages("vulkansdk", { links = { "slang" } })
    -- The offline precompile driver reads the description manifest (JSONL).
    add_packages("nlohmann_json")
