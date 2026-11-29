#pragma once

// ============================================================================
// INativePresentationSurface - the part of a native window the presentation
// path needs, and nothing else.
//
// INativeWindow derives from it: a top-level window is a presentation surface
// PLUS window policy (title, chrome, minimize/maximize, display). A surface
// with no window policy -- a tray popup, an offscreen drawable -- implements
// this narrow contract instead of pretending to be an INativeWindow.
//
// Every consumer on the presentation path (the device's surface registry, each
// backend's swapchain and surface context) talks to this interface only.
//
// COCOA-SAFE BY CONSTRUCTION: this header includes nothing. It must stay
// includable from Objective-C++ (.mm) translation units, and Core/Base.h pulls
// the reflection layer, whose struct Class collides with the ObjC Class typedef
// there. The Vulkan and GL handles are therefore opaque typedefs declared here
// rather than types pulled from the API headers.
//
// The Vulkan hooks are virtual with default answers, not conditional on a
// backend macro: a re-declared identical typedef is legal, so a translation unit
// that also includes vulkan.h or a GL header is fine, and INativeWindow keeps
// its own pure-virtual declarations -- a surface that cannot make a Vulkan
// surface still has to say so.
// ============================================================================

#include <vector>

// Opaque Vulkan handles, mirroring VK_DEFINE_HANDLE. Re-declaring the same
// typedef name for the same type is legal, so a translation unit that also
// includes vulkan.h compiles unchanged.
using VkInstance   = struct VkInstance_T*;
using VkSurfaceKHR = struct VkSurfaceKHR_T*;

/// Opaque GL context handle, platform-neutral: NSOpenGLContext* on macOS,
/// HGLRC on Windows, GLXContext on Linux, an EGLContext under Emscripten. The
/// real type stays behind void* so this header pulls no platform GL headers.
using GLContext = void*;

namespace ya
{

struct INativePresentationSurface
{
    virtual ~INativePresentationSurface() = default;

    /// True while this surface may be acquired and presented: false for a
    /// minimized window, a hidden popup, or a zero-extent target. The
    /// presentation path then skips acquire and present entirely.
    [[nodiscard]] virtual bool isPresentable() const = 0;

    /// Logical client size in points (the space pointer events use).
    virtual void getWindowSize(int &width, int &height) = 0;
    /// Back-buffer size in device pixels.
    virtual void getDrawableSize(int &width, int &height) = 0;
    /// Device pixels per logical point of this surface back buffer.
    [[nodiscard]] virtual float getDpiScale() const = 0;

    virtual bool onCreateVkSurface(VkInstance instance, VkSurfaceKHR *surface)
    {
        (void)instance;
        (void)surface;
        return false;
    }
    virtual void onDestroyVkSurface(VkInstance instance, VkSurfaceKHR *surface)
    {
        (void)instance;
        (void)surface;
    }
    virtual std::vector<const char *> onGetVkInstanceExtensions() { return {}; }

    /// GL context lifecycle, symmetric to the Vulkan surface methods above. A
    /// surface that answers false here is not a GL drawable, and a GL backend
    /// given one has nowhere to render.
    virtual bool onCreateGLContext(GLContext *context)
    {
        (void)context;
        return false;
    }
    /// Releases the drawable behind a context this surface created. By value,
    /// not an out-parameter like the Vulkan pair: the backend owns the handle
    /// and clears its own member, so there is nothing for the surface to null.
    virtual void onDestroyGLContext(GLContext context) { (void)context; }

    /// Per-frame half of the same lifecycle, for a surface that OWNS its GL
    /// context. A surface that answers true to onCreateGLContext must answer
    /// these too, because the backend then has no other way to bind the context
    /// or to push the finished frame to the screen. Passing a null context
    /// unbinds the current context on the calling thread, which is what a
    /// destroy has to do before the handle goes away.
    virtual bool onMakeCurrentGLContext(GLContext context)
    {
        (void)context;
        return false;
    }
    virtual bool onSwapGLBuffers(GLContext context)
    {
        (void)context;
        return false;
    }

    /// Resolves one GL entry point for the context this surface created. The
    /// backend loads them through this hook when the surface owns the context,
    /// because SDL_GL_GetProcAddress needs an SDL video device that a non-SDL
    /// surface never initialised. Returns nullptr for unknown names.
    virtual void *onGetGLProcAddress(const char *name)
    {
        (void)name;
        return nullptr;
    }

    /// Backend-neutral native handle: an SDL_Window* on this engine, or whatever
    /// the platform layer created. Vulkan does not need it (onCreateVkSurface
    /// already carries the handle), but a GL or Metal backend must create its
    /// own context from the window -- and making them cast their way to a
    /// concrete window type would put RTTI on the surface path.
    ///
    /// Returns nullptr when the surface has no window (an offscreen target).
    [[nodiscard]] virtual void *getNativeWindowHandle() const { return nullptr; }
};

} // namespace ya
