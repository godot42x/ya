#pragma once

// GL entry points: the ONE place where "who provides glClear" differs per platform.
//
// This is the platform seam of the GL backend, entry loading. Everything above
// this header -- device, surface, command sink, resource factory -- calls GL
// through these declarations and never learns which platform resolved them.
//
//   desktop GL 3.3   glad, loaded from the context the platform created.
//   GLES3 / WebGL2   nothing to load: Emscripten links the GLES3 C entry points
//                    against WebGL calls at link time, so they are always
//                    present. There is no loader to call, which is why
//                    loadEntries() answers true instead of pretending to load.

#if defined(__EMSCRIPTEN__)
    #include <GLES3/gl3.h>
#else
    #include <glad/glad.h>
#endif

namespace ya
{
namespace gl
{

/// How a caller resolves one GL symbol. The caller supplies the HOW; this
/// header decides WHETHER it is asked, which is the platform decision and
/// therefore belongs here and nowhere else.
using LoadProc = void *(*)(const char *);

/// Resolve this platform's GL entry points for the context that was just made
/// current.
///
/// \p loader is used on a platform that has a loader to drive (desktop: an SDL
/// window and a non-SDL surface resolve symbols differently). A platform with
/// no loader ignores it -- Emscripten's GLES3 declarations *are* the WebGL2
/// calls -- so a caller can pass one unconditionally and stay free of the
/// platform branch this header exists to hold.
///
/// False means the caller must not call GL at all: a backend that cannot
/// resolve glClear and then "reports success" is how a frame silently
/// disappears.
[[nodiscard]] bool loadEntries(LoadProc loader = nullptr);

/// glPolygonMode has no ES 3.0 equivalent and is not declared by the GLES3
/// headers, so it cannot be a plain symbol in a shared TU. The loader fills it
/// on desktop; where the API has no such entry it stays null and the caller
/// reports the absence once instead of silently drawing filled triangles for a
/// wireframe request.
using PolygonModeProc = void (*)(GLenum face, GLenum mode);
extern PolygonModeProc polygonMode;

/// glDrawElementsInstancedBaseVertex, same reason and same shape: desktop GL has
/// it (3.2+), ES 3.0 / WebGL2 has no base-vertex draw at all. A caller that
/// passes a vertex offset must either honour it or say it cannot -- dropping it
/// silently draws other geometry.
using DrawElementsBaseVertexProc = void (*)(GLenum mode, GLsizei count, GLenum type, const void *indices,
                                            GLint baseVertex);
extern DrawElementsBaseVertexProc drawElementsBaseVertex;

using DrawElementsInstancedBaseVertexProc = void (*)(GLenum mode, GLsizei count, GLenum type, const void *indices,
                                                     GLsizei instanceCount, GLint baseVertex);
extern DrawElementsInstancedBaseVertexProc drawElementsInstancedBaseVertex;

} // namespace gl
} // namespace ya
