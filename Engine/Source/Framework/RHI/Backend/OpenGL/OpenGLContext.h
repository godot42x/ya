#pragma once

#include "RHI/Render.h"

#include "glad/glad.h"

#include <string>

namespace ya
{

struct INativeWindow;

/// The GL device context for one window.
///
/// GL has exactly one current context per thread, and that context is where
/// every object of this backend lives: textures, buffers, samplers and, in the
/// command-sink step, the single state block. There is no device object to hand
/// around, so this type owns the one thing there is -- the context -- and the
/// rule that follows from it: a caller that creates resources makes this current
/// first, and one process never has two current contexts.
///
/// macOS exposes GL 4.1 core through CGL/NSOpenGL; SDL picks that pixel format
/// when the context is created. The window must already have been created with
/// SDL_WINDOW_OPENGL (WindowCreateInfo::renderAPI == OpenGL does that).
struct OpenGLContext
{
  public:
    OpenGLContext() = default;
    ~OpenGLContext();

    OpenGLContext(const OpenGLContext&)            = delete;
    OpenGLContext& operator=(const OpenGLContext&) = delete;

    /// Creates the context on the window's native handle and makes it current.
    /// bVSync is the swap interval the present requests; the engine's swapchain
    /// present mode is mapped onto it when the surface step lands.
    [[nodiscard]] bool create(INativeWindow& window, bool bVSync);

    /// Releases the context. The context is made not-current first, because
    /// deleting a current GL context is undefined on every platform.
    void destroy();

    [[nodiscard]] bool   isValid() const { return _context != nullptr; }
    [[nodiscard]] GLuint defaultFramebuffer() const { return 0; }
    [[nodiscard]] void*  nativeContext() const { return _context; }

    /// Makes this context current on the calling thread. False means the window
    /// or the context is gone (a destroyed window's context cannot be current).
    [[nodiscard]] bool makeCurrent();

    /// Presents the default framebuffer: the swap, which is the only step of GL
    /// presentation that is not a command. Returns false when the window cannot
    /// be swapped (minimized, destroyed).
    [[nodiscard]] bool swapBuffers();

    /// GL_VERSION / GL_RENDERER / GL_VENDOR, read once at creation.
    [[nodiscard]] RenderDeviceInfo getDeviceInfo() const;
    [[nodiscard]] uint32_t         versionMajor() const { return _versionMajor; }
    [[nodiscard]] uint32_t         versionMinor() const { return _versionMinor; }
    /// What this backend requires: GL 3.3 core, the floor for vertex array
    /// objects, sampler objects and glDrawElementsBaseVertex.
    [[nodiscard]] bool supportsRequiredVersion() const;

    /// Queries the resource/sink layer asks before it claims a capability.
    [[nodiscard]] bool  hasExtension(const char* name) const;
    [[nodiscard]] void* getProcAddress(const char* name) const;

  private:
    void*          _context      = nullptr;
    void*          _window       = nullptr;
    INativeWindow* _owner        = nullptr;
    uint32_t       _versionMajor = 0;
    uint32_t       _versionMinor = 0;
    std::string    _version;
    std::string    _renderer;
    std::string    _vendor;
};

} // namespace ya
