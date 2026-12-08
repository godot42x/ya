#include "GLProc.h"

namespace ya
{
namespace gl
{

PolygonModeProc                     polygonMode                     = nullptr;
DrawElementsBaseVertexProc          drawElementsBaseVertex          = nullptr;
DrawElementsInstancedBaseVertexProc drawElementsInstancedBaseVertex = nullptr;

bool loadEntries(LoadProc loader)
{
#if defined(__EMSCRIPTEN__)
    // Nothing to resolve, and that is a fact rather than an optimisation:
    // Emscripten's GLES3 declarations are direct bindings to WebGL2 calls, so a
    // function pointer table would only add a level of indirection between the
    // engine and the browser.
    (void)loader;
    return true;
#else
    // Desktop: the context exists (the window was created for it), and glad
    // resolves the rest. The caller's loader wins when it supplied one -- a
    // surface-owned context has to resolve its own symbols, because SDL's
    // loader needs an SDL video device the process may never have initialised.
    const bool loaded = loader != nullptr
                            ? gladLoadGLLoader(reinterpret_cast<GLADloadproc>(loader)) != 0
                            : gladLoadGL() != 0;
    // glPolygonMode has no ES equivalent, so it is a resolved pointer rather
    // than a symbol; filling it here is what makes "wireframe" a capability
    // answer instead of a silent no-op on desktop.
    polygonMode = loaded ? glad_glPolygonMode : nullptr;
    // Base-vertex indexed draws: desktop GL 3.2+ has the entry point, ES does
    // not, so the pointer is the seam that lets one call site honour the offset
    // where it exists and report its absence where it does not.
    drawElementsBaseVertex          = loaded ? glad_glDrawElementsBaseVertex : nullptr;
    drawElementsInstancedBaseVertex = loaded ? glad_glDrawElementsInstancedBaseVertex : nullptr;
    return loaded;
#endif
}

} // namespace gl
} // namespace ya
