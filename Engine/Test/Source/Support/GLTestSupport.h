#pragma once

#if defined(__EMSCRIPTEN__)
    #include <GLES3/gl3.h>
#else
    #include <glad/glad.h>
#endif

namespace ya::test
{

/// A test image links its own static glad table, separate from the one the GL
/// backend loads. Raw GL calls from a test only work after this image's table
/// has been resolved against the context the backend made current.
inline bool loadGLEntryPoints()
{
#if defined(__EMSCRIPTEN__)
    return true; // Emscripten's GLES3 declarations are linked to WebGL2 calls.
#else
    return gladLoadGL() != 0;
#endif
}

} // namespace ya::test
