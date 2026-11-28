#include "OpenGLContext.h"

#include "RHI/NativeWindow.h"

#include "Core/Log.h"

#include <SDL3/SDL.h>

#include <cstdlib>
#include <cstring>

namespace ya
{

namespace
{

/// The context that is current on this thread, if any. GL's rule is one current
/// context per thread; tracking it here turns "two contexts both believe they
/// are current" from a state that silently corrupts objects into a reported
/// mistake.
OpenGLContext* g_currentContext = nullptr;

bool parseVersion(const char* versionString, uint32_t& major, uint32_t& minor)
{
    if (versionString == nullptr) {
        return false;
    }
    const char* cursor = versionString;
    // "4.1 ATI-..." / "4.1 Metal - ..." / "OpenGL ES 3.2 ..."
    while (*cursor != '\0' && (*cursor < '0' || *cursor > '9')) {
        ++cursor;
    }
    if (*cursor == '\0') {
        return false;
    }
    char* end = nullptr;
    major     = static_cast<uint32_t>(std::strtoul(cursor, &end, 10));
    if (end == nullptr || *end != '.') {
        return false;
    }
    minor = static_cast<uint32_t>(std::strtoul(end + 1, nullptr, 10));
    return true;
}

std::string glStringOrEmpty(GLenum name)
{
    const GLubyte* value = glGetString(name);
    return value != nullptr ? std::string(reinterpret_cast<const char*>(value)) : std::string{};
}

} // namespace

OpenGLContext::~OpenGLContext()
{
    destroy();
}

bool OpenGLContext::create(INativeWindow& window, bool bVSync)
{
    if (_context != nullptr) {
        YA_CORE_ERROR("OpenGLContext::create: a context is already created; destroy it first");
        return false;
    }
    _window = window.getNativeWindowHandle();
    if (_window == nullptr) {
        YA_CORE_ERROR("OpenGLContext::create: window has no native handle");
        return false;
    }
    _owner = &window;

    // Attributes must be set before the context is created. The window itself is
    // created by the host with SDL_WINDOW_OPENGL (WindowCreateInfo::renderAPI);
    // depth/stencil defaults are the platform's, which is why the render-target
    // formats of a frame are explicit rather than inherited.
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 4);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 1);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
    SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);

    SDL_Window* sdlWindow = static_cast<SDL_Window*>(_window);
    _context = SDL_GL_CreateContext(sdlWindow);
    if (_context == nullptr) {
        YA_CORE_ERROR("OpenGLContext::create: SDL_GL_CreateContext failed: {}", SDL_GetError());
        return false;
    }

    if (!makeCurrent()) {
        YA_CORE_ERROR("OpenGLContext::create: SDL_GL_MakeCurrent failed: {}", SDL_GetError());
        destroy();
        return false;
    }

    if (gladLoadGLLoader(reinterpret_cast<GLADloadproc>(SDL_GL_GetProcAddress)) == 0) {
        YA_CORE_ERROR("OpenGLContext::create: loading the GL entry points failed");
        destroy();
        return false;
    }

    GLint major = 0;
    GLint minor = 0;
    glGetIntegerv(GL_MAJOR_VERSION, &major);
    glGetIntegerv(GL_MINOR_VERSION, &minor);
    _versionMajor = static_cast<uint32_t>(major);
    _versionMinor = static_cast<uint32_t>(minor);
    _version  = glStringOrEmpty(GL_VERSION);
    _renderer = glStringOrEmpty(GL_RENDERER);
    _vendor   = glStringOrEmpty(GL_VENDOR);
    if (_versionMajor == 0 && !parseVersion(_version.c_str(), _versionMajor, _versionMinor)) {
        YA_CORE_ERROR("OpenGLContext::create: could not read the GL version ('{}')", _version);
        destroy();
        return false;
    }

    if (!SDL_GL_SetSwapInterval(bVSync ? 1 : 0)) {
        // A driver that refuses the interval still presents; the swap just runs
        // unsynchronized. Report it instead of pretending the mode was applied.
        YA_CORE_WARN("OpenGLContext::create: SDL_GL_SetSwapInterval({}) failed: {}",
                     bVSync ? 1 : 0, SDL_GetError());
    }
    while (glGetError() != GL_NO_ERROR) {
    }

    if (!supportsRequiredVersion()) {
        YA_CORE_ERROR("OpenGLContext::create: GL {}.{} is below this backend's 3.3 core floor",
                      _versionMajor, _versionMinor);
        destroy();
        return false;
    }

    YA_CORE_INFO("OpenGLContext: GL {}.{} renderer='{}' vendor='{}'", _versionMajor,
                 _versionMinor, _renderer, _vendor);
    return true;
}

void OpenGLContext::destroy()
{
    if (_context == nullptr) {
        return;
    }
    // Deleting a current context is undefined: release the current binding first.
    if (g_currentContext == this) {
        if (_window != nullptr) {
            SDL_GL_MakeCurrent(static_cast<SDL_Window*>(_window), nullptr);
        }
        g_currentContext = nullptr;
    }
    SDL_GL_DestroyContext(static_cast<SDL_GLContext>(_context));
    _context      = nullptr;
    _window       = nullptr;
    _owner        = nullptr;
    _versionMajor = 0;
    _versionMinor = 0;
    _version.clear();
    _renderer.clear();
    _vendor.clear();
}

bool OpenGLContext::makeCurrent()
{
    if (_context == nullptr || _window == nullptr) {
        return false;
    }
    if (!SDL_GL_MakeCurrent(static_cast<SDL_Window*>(_window), static_cast<SDL_GLContext>(_context))) {
        return false;
    }
    g_currentContext = this;
    return true;
}

bool OpenGLContext::swapBuffers()
{
    if (_window == nullptr) {
        return false;
    }
    if (g_currentContext != this && !makeCurrent()) {
        return false;
    }
    return SDL_GL_SwapWindow(static_cast<SDL_Window*>(_window));
}

RenderDeviceInfo OpenGLContext::getDeviceInfo() const
{
    return RenderDeviceInfo{
        .name       = _renderer,
        .driver     = _vendor,
        .apiVersion = _version,
    };
}

bool OpenGLContext::supportsRequiredVersion() const
{
    if (_versionMajor > 3) {
        return true;
    }
    return _versionMajor == 3 && _versionMinor >= 3;
}

bool OpenGLContext::hasExtension(const char* name) const
{
    if (name == nullptr || _context == nullptr) {
        return false;
    }
    GLint count = 0;
    glGetIntegerv(GL_NUM_EXTENSIONS, &count);
    for (GLint i = 0; i < count; ++i) {
        const GLubyte* extension = glGetStringi(GL_EXTENSIONS, static_cast<GLuint>(i));
        if (extension != nullptr && std::strcmp(reinterpret_cast<const char*>(extension), name) == 0) {
            return true;
        }
    }
    return false;
}

void* OpenGLContext::getProcAddress(const char* name) const
{
    return name != nullptr ? reinterpret_cast<void*>(SDL_GL_GetProcAddress(name)) : nullptr;
}

} // namespace ya
