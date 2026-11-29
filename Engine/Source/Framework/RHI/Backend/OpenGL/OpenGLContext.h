#pragma once

#include "RHI/Core/INativePresentationSurface.h"
#include "RHI/Render.h"

#include "glad/glad.h"

#include <string>

namespace ya
{

/// The GL device context for one surface.
///
/// GL has exactly one current context per thread, and that context is where
/// every object of this backend lives: textures, buffers, samplers and the
/// single state block. There is no device object to hand around, so this type
/// owns the one thing there is -- the context -- and the rule that follows from
/// it: a caller that creates resources makes this current first, and one process
/// never has two current contexts.
///
/// The SURFACE owns the drawable, so the surface creates and releases the
/// context; this type only holds the handle and answers questions about it.
/// Keeping the two apart is what lets the same backend run on an SDL window and
/// on a surface that is not a window at all.
struct YA_RHI_BACKEND_API OpenGLContext
{
  public:
    OpenGLContext() = default;
    ~OpenGLContext();

    OpenGLContext(const OpenGLContext&)            = delete;
    OpenGLContext& operator=(const OpenGLContext&) = delete;

    /// Creates the context through the surface and makes it current.
    /// bVSync is the swap interval the present requests.
    [[nodiscard]] bool create(INativePresentationSurface& surface, bool bVSync);

    /// Releases the context. The context is made not-current first, because
    /// deleting a current GL context is undefined on every platform.
    void destroy();

    [[nodiscard]] bool   isValid() const { return _context != nullptr; }
    [[nodiscard]] GLuint defaultFramebuffer() const { return 0; }
    [[nodiscard]] void*  nativeContext() const { return _context; }

    /// Makes this context current on the calling thread. False means the
    /// surface or the context is gone (a destroyed surface's context cannot be
    /// current).
    [[nodiscard]] bool makeCurrent();

    /// Presents the default framebuffer: the swap, which is the only step of GL
    /// presentation that is not a command. Returns false when the surface cannot
    /// be swapped (minimized, destroyed).
    [[nodiscard]] bool swapBuffers();

    /// Applies a swap interval to this context. The interval is a property of the
    /// context that is current on the calling thread, so a caller that presents
    /// through a surface asks here instead of owning a second copy of the request.
    /// A driver that refuses it still presents; the refusal is reported.
    [[nodiscard]] bool setSwapInterval(bool bVSync);

    /// GL_VERSION / GL_RENDERER / GL_VENDOR, read once at creation.
    [[nodiscard]] RenderDeviceInfo getDeviceInfo() const;
    [[nodiscard]] uint32_t         versionMajor() const { return _versionMajor; }
    [[nodiscard]] uint32_t         versionMinor() const { return _versionMinor; }
    /// What this backend requires: GL 3.3 core, the floor for vertex array
    /// objects, sampler objects and glDrawElementsBaseVertex.
    [[nodiscard]] bool supportsRequiredVersion() const;

    /// True when this is a GLES / WebGL2 context rather than a desktop one.
    ///
    /// Read from the context's own GL_VERSION string ("OpenGL ES 3.2 ..."), not
    /// from a build define: a platform can serve either, and what a program has to
    /// be written for is the context this process got.
    [[nodiscard]] bool isEsContext() const { return _bEsContext; }

    /// Queries the resource/sink layer asks before it claims a capability.
    [[nodiscard]] bool  hasExtension(const char* name) const;
    [[nodiscard]] void* getProcAddress(const char* name) const;

  private:
    INativePresentationSurface* _surface      = nullptr;
    void*                       _context      = nullptr;
    uint32_t                    _versionMajor = 0;
    uint32_t                    _versionMinor = 0;
    bool                        _bEsContext   = false;
    std::string                 _version;
    std::string                 _renderer;
    std::string                 _vendor;
};

} // namespace ya
