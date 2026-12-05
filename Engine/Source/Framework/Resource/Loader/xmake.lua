-- Resource loader: the TinyGLTF decode support that turns a glb product back
-- into engine data, on the imported-data contracts from ya-resource-core. No
-- RHI/GUI/Host reach. Model authoring importers (glTF/Assimp) live in
-- ya-resource-import, which only tools and the editor link.
target("ya-resource-loader")
    -- This module exposes no API of its own: it is the one TinyGLTF decoding TU
    -- that turns a glb product back into engine data, and its public headers are
    -- the contracts it already depends on. Built as a shared library it exported
    -- nothing, so LINK could not open its import library. Static is what it is.
    set_kind("static")
    add_includedirs("./0_include", { public = true })
    -- The glb decoder is the only translation unit left here; the single-header
    -- implementation stays out of the unity build.
    -- Same as Resource/STB.cpp: one implementation shared across the DLL
    -- boundary with ya-resource-runtime and ya-resource-import, so this TU keeps
    -- default visibility while the rest of the module hides.
    add_files("Model/TinyGLTF.cpp", {
        unity_ignored = true,
        cxflags = (not is_plat("windows")) and "-fvisibility=default" or nil,
    })
    add_headerfiles("./0_include/**.h", { public = true })
    add_headerfiles("**.h")
    add_deps("ya-foundation-core", "ya-resource-core", { public = true })
    add_packages("tinygltf", "stb")
