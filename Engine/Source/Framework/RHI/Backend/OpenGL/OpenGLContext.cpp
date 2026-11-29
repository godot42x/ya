#include "OpenGLContext.h"

#include "GLProc.h"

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

/// Entry loading runs through the surface's hook, so this has to be a plain
/// function pointer: glad takes no userdata. Only one context is created or
/// destroyed at a time per thread, and the pointer is cleared right after the
/// load, so a stray call cannot outlive it.
INativePresentationSurface* g_procSurface = nullptr;

void* glProcFromSurface(const char* name)
{
    return g_procSurface != nullptr ? g_procSurface->onGetGLProcAddress(name) : nullptr;
}

} // namespace

OpenGLContext::~OpenGLContext()
{
    destroy();
}

bool OpenGLContext::create(INativePresentationSurface& surface, bool bVSync)
{
    if (_context != nullptr) {
        YA_CORE_ERROR("OpenGLContext::create: a context is already created; destroy it first");
        return false;
    }
    _surface = &surface;

    // The attributes that decide the profile belong to the window that will own
    // the drawable, so they are set where the window is created
    // (SDLNativeWindow::recreate), not here: SDL reads them at SDL_CreateWindow
    // and SDL_GL_CreateContext refuses a window built for another API.
    if (!surface.onCreateGLContext(&_context) || _context == nullptr) {
        YA_CORE_ERROR("OpenGLContext::create: the surface could not create a GL context");
        _surface = nullptr;
        return false;
    }

    if (!makeCurrent()) {
        YA_CORE_ERROR("OpenGLContext::create: the surface could not make the context current");
        destroy();
        return false;
    }

    g_procSurface = &surface;
    const bool loaded = gl::loadEntries(&glProcFromSurface);
    g_procSurface = nullptr;
    if (!loaded) {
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
    // "OpenGL ES 3.2 ..." is the only thing that distinguishes an ESSL context from
    // a desktop one: GL_MAJOR_VERSION answers the same numbers for both, and the
    // profile is what a shader's version line has to match.
    _bEsContext = _version.rfind("OpenGL ES", 0) == 0;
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
        _surface = nullptr;
        return;
    }
    // Deleting a current context is undefined: release the current binding first.
    if (g_currentContext == this) {
        if (_surface != nullptr) {
            (void)_surface->onMakeCurrentGLContext(nullptr);
        }
        g_currentContext = nullptr;
    }
    if (_surface != nullptr) {
        _surface->onDestroyGLContext(_context);
    }
    _context      = nullptr;
    _surface      = nullptr;
    _versionMajor = 0;
    _versionMinor = 0;
    _bEsContext   = false;
    _version.clear();
    _renderer.clear();
    _vendor.clear();
}

bool OpenGLContext::setSwapInterval(bool bVSync)
{
    if (!makeCurrent()) {
        return false;
    }
    if (!SDL_GL_SetSwapInterval(bVSync ? 1 : 0)) {
        YA_CORE_WARN("OpenGLContext::setSwapInterval({}): {}", bVSync ? 1 : 0, SDL_GetError());
        return false;
    }
    return true;
}

bool OpenGLContext::makeCurrent()
{
    if (_context == nullptr || _surface == nullptr) {
        return false;
    }
    if (!_surface->onMakeCurrentGLContext(_context)) {
        return false;
    }
    g_currentContext = this;
    return true;
}

bool OpenGLContext::swapBuffers()
{
    if (_surface == nullptr) {
        return false;
    }
    if (g_currentContext != this && !makeCurrent()) {
        return false;
    }
    return _surface->onSwapGLBuffers(_context);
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
    if (name == nullptr || _surface == nullptr) {
        return nullptr;
    }
    return _surface->onGetGLProcAddress(name);
}

} // namespace ya
