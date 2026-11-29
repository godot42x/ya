#include "RHI/NativeWindow.h"

#include "Core/Log.h"
#include "Core/System/VirtualFileSystem.h"
#include "SDL3/SDL.h"

#include <algorithm>
#include <cmath>
#include <filesystem>

#if USE_VULKAN
    #include "SDL3/SDL_vulkan.h"
#endif

namespace ya
{

namespace
{

std::string& processIconPathStorage()
{
    static std::string path{kDefaultWindowIconPath};
    return path;
}

std::filesystem::path resolveWindowIconFile(const std::string& path)
{
    std::error_code ec;
    const std::filesystem::path input(path);
    if (std::filesystem::is_regular_file(input, ec)) {
        return input;
    }
    if (VirtualFileSystem* vfs = VirtualFileSystem::get()) {
        const std::filesystem::path translated = vfs->translatePath(path);
        if (std::filesystem::is_regular_file(translated, ec)) {
            return translated;
        }
    }
    return {};
}

bool applyWindowIcon(SDL_Window* window, const std::string& path)
{
    if (!window || path.empty()) {
        return false;
    }
    const std::filesystem::path file = resolveWindowIconFile(path);
    if (file.empty()) {
        YA_CORE_WARN("Window icon not found: {}", path);
        return false;
    }

    const std::string ext = file.extension().string();
    SDL_Surface*      loaded = nullptr;
    if (ext == ".bmp" || ext == ".BMP") {
        loaded = SDL_LoadBMP(file.string().c_str());
    }
    else {
        loaded = SDL_LoadPNG(file.string().c_str());
    }
    if (!loaded) {
        YA_CORE_WARN("Failed to load window icon '{}': {}", file.string(), SDL_GetError());
        return false;
    }

    SDL_Surface* icon = SDL_ConvertSurface(loaded, SDL_PIXELFORMAT_RGBA32);
    SDL_DestroySurface(loaded);
    if (!icon) {
        YA_CORE_WARN("Failed to convert window icon '{}': {}", file.string(), SDL_GetError());
        return false;
    }

    const bool ok = SDL_SetWindowIcon(window, icon);
    if (!ok) {
        YA_CORE_WARN("Failed to set window icon: {}", SDL_GetError());
    }
    SDL_DestroySurface(icon);
    return ok;
}

} // namespace

void setProcessWindowIconPath(std::string path)
{
    if (path.empty()) {
        processIconPathStorage() = std::string(kDefaultWindowIconPath);
        return;
    }
    processIconPathStorage() = std::move(path);
}

const std::string& processWindowIconPath()
{
    return processIconPathStorage();
}

SDLNativeWindow::~SDLNativeWindow()
{
    YA_CORE_INFO("SDLNativeWindow::~SDLNativeWindow()");
    destroy();
}

bool SDLNativeWindow::init()
{
    YA_CORE_INFO("SDLNativeWindow::init()");
    // "Was anything up?" is not "is video up?": SDL_WasInit returns the
    // intersection of the requested flags with what is initialized, so another
    // subsystem bringing up events made this answer non-zero while video stayed
    // down. SDL_GL_SetAttribute then refuses every attribute with "Video
    // subsystem has not been initialized", silently leaving a legacy context
    // behind a backend that asked for 4.1 core.
    const SDL_InitFlags required = SDL_INIT_VIDEO | SDL_INIT_EVENTS;
    if ((SDL_WasInit(required) & required) == required) {
        return true;
    }
    if (!SDL_Init(required)) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "failed to initialize SDL: %s", SDL_GetError());
        return false;
    }
    return true;
}

bool SDLNativeWindow::recreate(const WindowCreateInfo &ci)
{
    // Recreating replaces this window, so the previous native window has to go
    // first. Leaking it also leaked its GL context on a backend switch, and left
    // two top-level windows on screen.
    destroy();

    int flags = 0;
    switch (ci.renderAPI) {
    case ERenderAPI::Vulkan: flags |= SDL_WINDOW_VULKAN; break;
    case ERenderAPI::OpenGL: {
        // SDL fixes the backend flags when the window is created, so a GL window
        // must be built as one from the start: SDL reads these attributes here,
        // and SDL_GL_CreateContext refuses a window created for Vulkan. A
        // rejected attribute is not a detail -- the window still gets built, but
        // as a different profile, and the backend's entry points then never
        // resolve. Reported rather than ignored, because that failure used to
        // surface much later as a jump to a null function pointer.
        //
        // The version is the PLATFORM's, not a preference: desktop asks for 4.1
        // core (the newest macOS offers) and Emscripten asks for ES 3.0 /
        // WebGL2. Asking a browser for a desktop profile is not a smaller
        // request but a different one, and SDL answers it with a WebGL1 context
        // that no ES3 entry point works against.
#if defined(__EMSCRIPTEN__)
        const bool bProfile = SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3) &&
                              SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0) &&
                              SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
        SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
        SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);
        if (!bProfile) {
            YA_CORE_ERROR("native window: could not request an ES 3.0 context: {}", SDL_GetError());
        }
#else
        const bool bProfile = SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 4) &&
                              SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 1) &&
                              SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
        SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
        SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
        SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);
        if (!bProfile) {
            YA_CORE_ERROR("native window: could not request a 4.1 core GL profile: {}", SDL_GetError());
        }
#endif
        flags |= SDL_WINDOW_OPENGL;
        break;
    }
    case ERenderAPI::None:
    case ERenderAPI::DirectX12:
    case ERenderAPI::Metal:
    case ERenderAPI::ENUM_MAX: UNREACHABLE(); break;
    }
    if (ci.bResizable) {
        flags |= SDL_WINDOW_RESIZABLE;
    }
    if (ci.bBorderless) {
        flags |= SDL_WINDOW_BORDERLESS;
    }
    if (ci.bAlwaysOnTop) {
        flags |= SDL_WINDOW_ALWAYS_ON_TOP;
    }
    if (ci.bTransparent) {
        flags |= SDL_WINDOW_TRANSPARENT;
    }
    if (ci.bNotFocusable) {
        flags |= SDL_WINDOW_NOT_FOCUSABLE;
        // NOT_FOCUSABLE stops the window becoming key, but showing it still
        // activates the application and drags the machine user's Space to this
        // window -- the very interrupt the flag is meant to prevent. Suppress it.
        SDL_SetHint(SDL_HINT_WINDOW_ACTIVATE_WHEN_SHOWN, "0");
    }
    if (ci.bUtility) {
        flags |= SDL_WINDOW_UTILITY;
    }
    if (ci.bHidden) {
        flags |= SDL_WINDOW_HIDDEN;
    }
    // The back buffer is device pixels. Without this flag SDL keeps the
    // drawable equal to the logical size and the OS magnifies the window.
    flags |= SDL_WINDOW_HIGH_PIXEL_DENSITY;

    SDL_Window *window = SDL_CreateWindow(ci.title.c_str(), static_cast<int>(ci.width), static_cast<int>(ci.height), flags);
    if (!window) {
        YA_CORE_ERROR("Failed to create window: {}", SDL_GetError());
        return false;
    }
    nativeWindowHandle = window;
    // Per-window content scale (== device pixel ratio). MUST be queried AFTER
    // creation: the scale belongs to the window's display, so asking before the
    // window exists always answered 1.0 and the whole app then rendered at 1x
    // on a 2x display (macOS upscaled the frame -> everything, text and edges
    // alike, came out soft). Use the window's own display rather than the
    // primary one, or a window on a secondary HiDPI monitor inherits the
    // primary's scale.
    refreshDpiScale();
    {
        int logicalW = 0, logicalH = 0, pixelW = 0, pixelH = 0;
        SDL_GetWindowSize(window, &logicalW, &logicalH);
        SDL_GetWindowSizeInPixels(window, &pixelW, &pixelH);
        YA_CORE_INFO("window created: scale {}, logical {}x{}, drawable {}x{}, requested {}x{}",
                     dpiScale, logicalW, logicalH, pixelW, pixelH, ci.width, ci.height);
    }
    if (ci.bAlwaysOnTop) {
        (void)SDL_SetWindowAlwaysOnTop(window, true);
    }
    const std::string& iconPath = ci.iconPath.empty() ? processWindowIconPath() : ci.iconPath;
    (void)applyWindowIcon(window, iconPath);
    _createInfo = ci;
    return true;
}

bool SDLNativeWindow::recreateForAPI(ERenderAPI::T api)
{
    if (nativeWindowHandle == nullptr) {
        YA_CORE_ERROR("SDLNativeWindow::recreateForAPI: no window to rebuild; call recreate() first");
        return false;
    }
    if (api == _createInfo.renderAPI) {
        return true;
    }
    // The surface type is fixed at SDL_CreateWindow, so hosting another API
    // means another window. Visibility is carried over: a launch that hid the
    // window until its content was ready must not flash an empty one here.
    WindowCreateInfo ci = _createInfo;
    ci.renderAPI        = api;
    ci.bHidden          = isHidden();
    return recreate(ci);
}

void SDLNativeWindow::destroy()
{
    YA_CORE_INFO("SDLNativeWindow::destroy()");
    if (nativeWindowHandle) {
        (void)setHitTest(nullptr, nullptr);
        SDL_DestroyWindow(static_cast<SDL_Window *>(nativeWindowHandle));
        nativeWindowHandle = nullptr;
    }
}

void SDLNativeWindow::setTitle(const std::string &title)
{
    if (nativeWindowHandle) {
        SDL_SetWindowTitle(static_cast<SDL_Window *>(nativeWindowHandle), title.c_str());
    }
}

bool SDLNativeWindow::setIcon(const std::string& path)
{
    if (!nativeWindowHandle) {
        return false;
    }
    const std::string& iconPath = path.empty() ? processWindowIconPath() : path;
    return applyWindowIcon(static_cast<SDL_Window *>(nativeWindowHandle), iconPath);
}

uint32_t SDLNativeWindow::getWindowID() const
{
    return nativeWindowHandle ? SDL_GetWindowID(static_cast<SDL_Window *>(nativeWindowHandle)) : 0;
}

void SDLNativeWindow::getWindowSize(int &width, int &height)
{
    SDL_GetWindowSize(static_cast<SDL_Window *>(nativeWindowHandle), &width, &height);
}

void SDLNativeWindow::getDrawableSize(int &width, int &height)
{
    if (!nativeWindowHandle) {
        width  = 0;
        height = 0;
        return;
    }
    SDL_GetWindowSizeInPixels(static_cast<SDL_Window *>(nativeWindowHandle), &width, &height);
}

bool SDLNativeWindow::isMinimized() const
{
    if (!nativeWindowHandle) {
        return false;
    }
    return (SDL_GetWindowFlags(static_cast<SDL_Window *>(nativeWindowHandle)) & SDL_WINDOW_MINIMIZED) != 0;
}

bool SDLNativeWindow::minimize()
{
    if (!nativeWindowHandle) {
        return false;
    }
    if (!SDL_MinimizeWindow(static_cast<SDL_Window *>(nativeWindowHandle))) {
        return false;
    }
    SDL_PumpEvents();
    return true;
}

bool SDLNativeWindow::restoreFromMinimize()
{
    if (!nativeWindowHandle) {
        return false;
    }
    if (!SDL_RestoreWindow(static_cast<SDL_Window *>(nativeWindowHandle))) {
        return false;
    }
    SDL_PumpEvents();
    return true;
}

bool SDLNativeWindow::isHidden() const
{
    if (!nativeWindowHandle) {
        return false;
    }
    return (SDL_GetWindowFlags(static_cast<SDL_Window *>(nativeWindowHandle)) & SDL_WINDOW_HIDDEN) != 0;
}

bool SDLNativeWindow::hide()
{
    if (!nativeWindowHandle) {
        return false;
    }
    return SDL_HideWindow(static_cast<SDL_Window *>(nativeWindowHandle));
}

bool SDLNativeWindow::show()
{
    if (!nativeWindowHandle) {
        return false;
    }
    return SDL_ShowWindow(static_cast<SDL_Window *>(nativeWindowHandle));
}

void SDLNativeWindow::refreshDpiScale()
{
    if (!nativeWindowHandle) {
        dpiScale = 1.0f;
        return;
    }
    // Drawable pixels per logical point. Display content scale stays 1 when
    // the back buffer is not high-density, so it is the wrong number here.
    const float density = SDL_GetWindowPixelDensity(static_cast<SDL_Window *>(nativeWindowHandle));
    dpiScale            = (density > 0.0f) ? density : 1.0f;
}

INativeWindow::FDrawableWindowSize INativeWindow::windowSizeForDrawablePixels(uint32_t pixelWidth, uint32_t pixelHeight)
{
    int windowW = 0, windowH = 0, drawableW = 0, drawableH = 0;
    getWindowSize(windowW, windowH);
    getDrawableSize(drawableW, drawableH);
    if (drawableW == static_cast<int>(pixelWidth) && drawableH == static_cast<int>(pixelHeight)) {
        return {.bMatches = true, .width = windowW, .height = windowH};
    }
    const float density = windowW > 0 && drawableW > 0 ? static_cast<float>(drawableW) / static_cast<float>(windowW) : 1.0f;
    return {
        .bMatches = false,
        .width    = std::max(1, static_cast<int>(std::lround(static_cast<float>(pixelWidth) / density))),
        .height   = std::max(1, static_cast<int>(std::lround(static_cast<float>(pixelHeight) / density))),
    };
}

bool SDLNativeWindow::setWindowSize(int width, int height)
{
    if (nativeWindowHandle) {
        SDL_SetWindowSize(static_cast<SDL_Window *>(nativeWindowHandle), width, height);
        return true;
    }
    YA_CORE_ERROR("Failed to set window size: native window handle is null.");
    return false;
}

bool SDLNativeWindow::setMinimumSize(int width, int height)
{
    if (!nativeWindowHandle || width <= 0 || height <= 0) {
        return false;
    }
    return SDL_SetWindowMinimumSize(static_cast<SDL_Window*>(nativeWindowHandle), width, height);
}

bool SDLNativeWindow::getWindowPosition(int& x, int& y) const
{
    x = 0;
    y = 0;
    if (!nativeWindowHandle) {
        return false;
    }
    return SDL_GetWindowPosition(static_cast<SDL_Window *>(nativeWindowHandle), &x, &y);
}

bool SDLNativeWindow::setWindowPosition(int x, int y)
{
    if (!nativeWindowHandle) {
        return false;
    }
    return SDL_SetWindowPosition(static_cast<SDL_Window *>(nativeWindowHandle), x, y);
}

int SDLNativeWindow::getDisplayIndex() const
{
    if (!nativeWindowHandle) {
        return -1;
    }
    const SDL_DisplayID current = SDL_GetDisplayForWindow(static_cast<SDL_Window *>(nativeWindowHandle));
    if (current == 0) {
        return -1;
    }
    int count = 0;
    SDL_DisplayID* displays = SDL_GetDisplays(&count);
    if (!displays) {
        return -1;
    }
    int index = -1;
    for (int i = 0; i < count; ++i) {
        if (displays[i] == current) {
            index = i;
            break;
        }
    }
    SDL_free(displays);
    return index;
}

std::string SDLNativeWindow::getDisplayName() const
{
    if (!nativeWindowHandle) {
        return {};
    }
    const SDL_DisplayID current = SDL_GetDisplayForWindow(static_cast<SDL_Window *>(nativeWindowHandle));
    if (current == 0) {
        return {};
    }
    const char* name = SDL_GetDisplayName(current);
    return name ? std::string(name) : std::string{};
}

bool SDLNativeWindow::isMaximized() const
{
    if (!nativeWindowHandle) {
        return false;
    }
    return (SDL_GetWindowFlags(static_cast<SDL_Window *>(nativeWindowHandle)) & SDL_WINDOW_MAXIMIZED) != 0;
}

bool SDLNativeWindow::maximize()
{
    if (!nativeWindowHandle) {
        return false;
    }
    if (!SDL_MaximizeWindow(static_cast<SDL_Window *>(nativeWindowHandle))) {
        return false;
    }
    SDL_PumpEvents();
    return true;
}

bool SDLNativeWindow::restoreFromMaximize()
{
    if (!nativeWindowHandle) {
        return false;
    }
    if (!SDL_RestoreWindow(static_cast<SDL_Window *>(nativeWindowHandle))) {
        return false;
    }
    SDL_PumpEvents();
    return true;
}

NativeWindowSafeArea SDLNativeWindow::getSafeArea() const
{
    NativeWindowSafeArea area;
    if (!nativeWindowHandle) {
        return area;
    }
    SDL_Rect rect{};
    if (!SDL_GetWindowSafeArea(static_cast<SDL_Window *>(nativeWindowHandle), &rect)) {
        return area;
    }
    area.x     = rect.x;
    area.y     = rect.y;
    area.w     = rect.w;
    area.h     = rect.h;
    area.valid = true;
    return area;
}

bool SDLNativeWindow::getBordersSize(int& top, int& left, int& bottom, int& right) const
{
    top = left = bottom = right = 0;
    if (!nativeWindowHandle) {
        return false;
    }
    return SDL_GetWindowBordersSize(static_cast<SDL_Window *>(nativeWindowHandle), &top, &left, &bottom, &right);
}

bool SDLNativeWindow::startTextInput()
{
    if (!nativeWindowHandle) {
        return false;
    }
    return SDL_StartTextInput(static_cast<SDL_Window *>(nativeWindowHandle));
}

bool SDLNativeWindow::stopTextInput()
{
    if (!nativeWindowHandle) {
        return false;
    }
    return SDL_StopTextInput(static_cast<SDL_Window *>(nativeWindowHandle));
}

bool SDLNativeWindow::setMouseGrab(bool grab)
{
    if (!nativeWindowHandle) {
        return false;
    }
    return SDL_SetWindowMouseGrab(static_cast<SDL_Window *>(nativeWindowHandle), grab);
}

bool SDLNativeWindow::setRelativeMouseMode(bool relative)
{
    if (!nativeWindowHandle) {
        return false;
    }
    return SDL_SetWindowRelativeMouseMode(static_cast<SDL_Window *>(nativeWindowHandle), relative);
}

bool SDLNativeWindow::setMouseConfineRect(const Rect2D* rect)
{
    if (!nativeWindowHandle) {
        return false;
    }
    auto* window = static_cast<SDL_Window *>(nativeWindowHandle);
    if (!rect) {
        return SDL_SetWindowMouseRect(window, nullptr);
    }
    const SDL_Rect sdlRect{
        .x = static_cast<int>(rect->pos.x),
        .y = static_cast<int>(rect->pos.y),
        .w = static_cast<int>(rect->extent.x),
        .h = static_cast<int>(rect->extent.y),
    };
    return SDL_SetWindowMouseRect(window, &sdlRect);
}

bool SDLNativeWindow::setGlobalMouseCapture(bool capture)
{
    return SDL_CaptureMouse(capture);
}

bool SDLNativeWindow::setBordered(bool bordered)
{
    if (!nativeWindowHandle) {
        return false;
    }
    return SDL_SetWindowBordered(static_cast<SDL_Window *>(nativeWindowHandle), bordered);
}

bool SDLNativeWindow::setMousePassthrough(bool enable)
{
    (void)enable;
    // SDL 3.4 has no mouse-passthrough window API. Click-through stays on
    // INativeWindow so backends/OS chrome can implement it; macOS uses AppKit.
    return false;
}

namespace
{

SDL_HitTestResult toSdlHitTest(ENativeWindowHitResult hit)
{
    switch (hit) {
    case ENativeWindowHitResult::Draggable: {
        return SDL_HITTEST_DRAGGABLE;
    }
    case ENativeWindowHitResult::ResizeTop: {
        return SDL_HITTEST_RESIZE_TOP;
    }
    case ENativeWindowHitResult::ResizeBottom: {
        return SDL_HITTEST_RESIZE_BOTTOM;
    }
    case ENativeWindowHitResult::ResizeLeft: {
        return SDL_HITTEST_RESIZE_LEFT;
    }
    case ENativeWindowHitResult::ResizeRight: {
        return SDL_HITTEST_RESIZE_RIGHT;
    }
    case ENativeWindowHitResult::ResizeTopLeft: {
        return SDL_HITTEST_RESIZE_TOPLEFT;
    }
    case ENativeWindowHitResult::ResizeTopRight: {
        return SDL_HITTEST_RESIZE_TOPRIGHT;
    }
    case ENativeWindowHitResult::ResizeBottomLeft: {
        return SDL_HITTEST_RESIZE_BOTTOMLEFT;
    }
    case ENativeWindowHitResult::ResizeBottomRight: {
        return SDL_HITTEST_RESIZE_BOTTOMRIGHT;
    }
    case ENativeWindowHitResult::Normal: {
        return SDL_HITTEST_NORMAL;
    }
    }
    return SDL_HITTEST_NORMAL;
}

SDL_HitTestResult SDLCALL dispatchNativeWindowHitTest(SDL_Window* /*window*/,
                                                      const SDL_Point* area,
                                                      void* userdata)
{
    auto* self = static_cast<SDLNativeWindow*>(userdata);
    if (!self || !area) {
        return SDL_HITTEST_NORMAL;
    }
    return toSdlHitTest(self->invokeHitTest(static_cast<float>(area->x), static_cast<float>(area->y)));
}

} // namespace

bool SDLNativeWindow::setHitTest(NativeWindowHitTestFn fn, void* userdata)
{
    _hitTest         = fn;
    _hitTestUserdata = userdata;
    if (!nativeWindowHandle) {
        return false;
    }
    auto* window = static_cast<SDL_Window *>(nativeWindowHandle);
    if (!fn) {
        return SDL_SetWindowHitTest(window, nullptr, nullptr);
    }
    return SDL_SetWindowHitTest(window, dispatchNativeWindowHitTest, this);
}

ENativeWindowHitResult SDLNativeWindow::invokeHitTest(float x, float y) const
{
    if (!_hitTest) {
        return ENativeWindowHitResult::Normal;
    }
    return _hitTest(_hitTestUserdata, x, y);
}

#if USE_VULKAN
bool SDLNativeWindow::onCreateVkSurface(VkInstance instance, VkSurfaceKHR *surface)
{
    if (!SDL_Vulkan_CreateSurface(static_cast<SDL_Window *>(nativeWindowHandle),
                                  instance,
                                  nullptr,
                                  surface))
    {
        YA_CORE_ERROR("Failed to create Vulkan surface: {}", SDL_GetError());
        return false;
    }
    YA_CORE_INFO("Vulkan surface created successfully.");
    return true;
}

void SDLNativeWindow::onDestroyVkSurface(VkInstance instance, VkSurfaceKHR *surface)
{
    SDL_Vulkan_DestroySurface(instance, *surface, nullptr);
    YA_CORE_INFO("Vulkan surface destroyed successfully.");
}

std::vector<const char *> SDLNativeWindow::onGetVkInstanceExtensions()
{
    Uint32 count = 0;
    const char *const *extensions = SDL_Vulkan_GetInstanceExtensions(&count);
    if (!extensions) {
        YA_CORE_ERROR("Failed to get Vulkan instance extensions: {}", SDL_GetError());
        return {};
    }
    return std::vector<const char *>(extensions, extensions + count);
}
#endif

// ---------------------------------------------------------------------------
// GL context lifecycle
//
// The window owns the drawable, so the window creates the context: SDL ties
// SDL_GL_CreateContext to the window it was asked to create for GL, and the
// attributes that decide the profile are read at SDL_CreateWindow. Keeping this
// here is what lets a GL backend live without a second window abstraction.
// ---------------------------------------------------------------------------

bool SDLNativeWindow::onCreateGLContext(GLContext *context)
{
    if (nativeWindowHandle == nullptr || context == nullptr) {
        return false;
    }
    SDL_GLContext created = SDL_GL_CreateContext(static_cast<SDL_Window *>(nativeWindowHandle));
    if (created == nullptr) {
        YA_CORE_ERROR("SDLNativeWindow::onCreateGLContext: {}", SDL_GetError());
        return false;
    }
    *context = static_cast<GLContext>(created);
    return true;
}

void SDLNativeWindow::onDestroyGLContext(GLContext context)
{
    if (context == nullptr) {
        return;
    }
    (void)SDL_GL_DestroyContext(static_cast<SDL_GLContext>(context));
}

bool SDLNativeWindow::onMakeCurrentGLContext(GLContext context)
{
    if (nativeWindowHandle == nullptr) {
        return false;
    }
    // A null context is a legal request: it unbinds whatever is current on this
    // thread, which is what a destroy has to do before the handle goes away.
    if (!SDL_GL_MakeCurrent(static_cast<SDL_Window *>(nativeWindowHandle), static_cast<SDL_GLContext>(context))) {
        YA_CORE_ERROR("SDLNativeWindow::onMakeCurrentGLContext: {}", SDL_GetError());
        return false;
    }
    return true;
}

bool SDLNativeWindow::onSwapGLBuffers(GLContext context)
{
    if (nativeWindowHandle == nullptr || context == nullptr) {
        return false;
    }
    if (!SDL_GL_SwapWindow(static_cast<SDL_Window *>(nativeWindowHandle))) {
        YA_CORE_ERROR("SDLNativeWindow::onSwapGLBuffers: {}", SDL_GetError());
        return false;
    }
    return true;
}

void *SDLNativeWindow::onGetGLProcAddress(const char *name)
{
    if (name == nullptr) {
        return nullptr;
    }
    return reinterpret_cast<void *>(SDL_GL_GetProcAddress(name));
}
} // namespace ya
