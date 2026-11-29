
#pragma once

#include "Core/Log.h"
#include "Core/Common/Types.h"
#include "RHI/Core/INativePresentationSurface.h"
#include "RHI/Render.h"

#include <string>
#include <string_view>
#include <vector>

namespace ya
{

/// Default Dock / taskbar icon. Games override this from `.yaproject` `icon`.
inline constexpr std::string_view kDefaultWindowIconPath = "Engine/Content/Branding/ya-icon.png";

/// Process-wide icon used when `WindowCreateInfo::iconPath` is empty.
/// Empty `path` restores `kDefaultWindowIconPath`.
YA_RHI_API void setProcessWindowIconPath(std::string path);
[[nodiscard]] YA_RHI_API const std::string& processWindowIconPath();

struct WindowCreateInfo
{
    uint32_t      index      = 0;
    ERenderAPI::T renderAPI  = ERenderAPI::None;
    std::string   title      = "Window Title";
    uint32_t      width      = 1024;
    uint32_t      height     = 768;
    float         scale       = 1.0f;
    bool          bResizable  = true;
    bool          bBorderless = false;
    bool          bAlwaysOnTop = false;
    bool          bTransparent = false;
    bool          bNotFocusable = false;
    bool          bUtility = false;
    bool          bMousePassthrough = false;
    /// Created without mapping (SDL_WINDOW_HIDDEN); the owner shows it when
    /// its content is ready — a launch phase must not flash an empty window.
    bool          bHidden = false;
    /// Empty = `processWindowIconPath()` (YA branding, or the packed game icon).
    std::string   iconPath;
};

struct NativeWindowSafeArea
{
    int  x     = 0;
    int  y     = 0;
    int  w     = 0;
    int  h     = 0;
    bool valid = false;
};

/// Non-client hit result in window coordinates (top-left origin).
/// SDL maps these onto `SDL_HitTestResult`; GUI chrome classifies first.
enum class ENativeWindowHitResult : uint8_t
{
    Normal,
    Draggable,
    ResizeTop,
    ResizeBottom,
    ResizeLeft,
    ResizeRight,
    ResizeTopLeft,
    ResizeTopRight,
    ResizeBottomLeft,
    ResizeBottomRight,
};

using NativeWindowHitTestFn = ENativeWindowHitResult (*)(void* userdata, float x, float y);

/// One native top-level window plus the backend surface hooks bound to it.
/// App/window policy belongs to higher-level host code; this interface only
/// represents the concrete native window object.
///
/// A window IS a presentation surface, so the presentation path -- the device's
/// surface registry, a backend's swapchain and surface context -- takes an
/// INativePresentationSurface and never needs window policy. Everything this
/// struct adds on top is window policy: title, chrome, minimize, display, input.
struct INativeWindow : public INativePresentationSurface
{
  protected:
    void *nativeWindowHandle = nullptr;
    float dpiScale           = 1.0f; // DPI scale factor, default is 1.0

  public:
    ~INativeWindow() override
    {
        YA_CORE_TRACE("INativeWindow::~INativeWindow()");
    }

    [[nodiscard]] void *getNativeWindowHandle() const override { return nativeWindowHandle; }

    /// Device pixels per logical point of this window's back buffer.
    /// `SDL_GetWindowPixelDensity`: 1 when the drawable matches the logical
    /// size, 2 on a Retina back buffer. Defaults to 1 when no native window
    /// exists (headless/scenario).
    [[nodiscard]] float getDpiScale() const override { return dpiScale; }

    /// A window presents while it is not minimized. A surface with its own
    /// notion of a presentable target (a popup, an offscreen drawable) derives
    /// from INativePresentationSurface directly instead of from a window.
    [[nodiscard]] bool isPresentable() const override { return !isMinimized(); }

    /// Rebuild this window for a different render API, or answer false when it
    /// cannot host that API -- the caller then has nowhere to render and must
    /// fail rather than silently fall back to another API. A backend whose
    /// presentation is not a window surface leaves this at false.
    virtual bool recreateForAPI(ERenderAPI::T api)
    {
        (void)api;
        return false;
    }

    // TODO: support multiple windows
    virtual bool init()                               = 0;
    virtual void destroy()                            = 0;
    virtual bool recreate(const WindowCreateInfo &ci) = 0;
    virtual void setTitle(const std::string &title)    = 0;
    /// PNG or BMP. Empty path applies `processWindowIconPath()`. Missing file
    /// is a warning, not a window-create failure.
    virtual bool setIcon(const std::string& path)
    {
        (void)path;
        return false;
    }
    [[nodiscard]] virtual uint32_t getWindowID() const = 0;

    /// Re-read per-monitor DPI. Default no-op when the backend has no display.
    virtual void refreshDpiScale() {}

    virtual bool startTextInput() { return false; }
    virtual bool stopTextInput() { return false; }
    virtual bool setMouseGrab(bool grab)
    {
        (void)grab;
        return false;
    }
    virtual bool setRelativeMouseMode(bool relative)
    {
        (void)relative;
        return false;
    }
    /// Confine the cursor to `rect` in window coordinates. Pass nullptr to clear.
    virtual bool setMouseConfineRect(const Rect2D* rect)
    {
        (void)rect;
        return false;
    }
    /// Continue receiving mouse moves after the cursor leaves this window
    /// (Win32 SetCapture / SDL_CaptureMouse). Does not grab or confine the cursor.
    virtual bool setGlobalMouseCapture(bool capture)
    {
        (void)capture;
        return false;
    }
    virtual bool setBordered(bool bordered)
    {
        (void)bordered;
        return false;
    }
    virtual bool setMousePassthrough(bool enable)
    {
        (void)enable;
        return false;
    }
    /// Pass `fn == nullptr` to restore default client hits.
    virtual bool setHitTest(NativeWindowHitTestFn fn, void* userdata)
    {
        (void)fn;
        (void)userdata;
        return false;
    }

    void getWindowSize(float &width, float &height)
    {
        int w = 0, h = 0;
        getWindowSize(w, h);
        width  = static_cast<float>(w);
        height = static_cast<float>(h);
    }
    /// Logical client size (points). Mouse events use this space.
    void getWindowSize(int &width, int &height) override = 0;
    /// Back-buffer pixels. Defaults to the logical size when the backend has
    /// no separate drawable.
    void getDrawableSize(int &width, int &height) override { getWindowSize(width, height); }
    /// Iconified / minimized. Present surfaces skip acquire while this is true.
    [[nodiscard]] virtual bool isMinimized() const { return false; }
    virtual bool minimize() { return false; }
    virtual bool restoreFromMinimize() { return false; }
    /// Order-out without destroying the session (last-tab drag pickup).
    [[nodiscard]] virtual bool isHidden() const { return false; }
    virtual bool hide() { return false; }
    virtual bool show() { return false; }
    virtual bool setWindowSize(int width, int height)
    {
        (void) width;
        (void) height;
        YA_CORE_ERROR("setWindowSize not implemented in INativeWindow");
        return false;
    }
    /// Window size whose drawable would be `pixelWidth` x `pixelHeight`.
    /// Does not resize. `bMatches` when the drawable is already that size.
    struct FDrawableWindowSize {
        bool bMatches = false;
        int  width    = 1;
        int  height   = 1;
    };
    [[nodiscard]] YA_RHI_API FDrawableWindowSize windowSizeForDrawablePixels(uint32_t pixelWidth, uint32_t pixelHeight);
    /// Smallest logical client size the user can drag the window to. Same
    /// space as `setWindowSize`. Default is a no-op (no minimum).
    virtual bool setMinimumSize(int width, int height)
    {
        (void)width;
        (void)height;
        return false;
    }
    virtual bool getWindowPosition(int& x, int& y) const
    {
        x = 0;
        y = 0;
        (void)x;
        (void)y;
        return false;
    }
    virtual bool setWindowPosition(int x, int y)
    {
        (void)x;
        (void)y;
        return false;
    }
    /// Index in the current `Os::displayCount()` list, or -1 if unknown.
    [[nodiscard]] virtual int getDisplayIndex() const { return -1; }
    [[nodiscard]] virtual std::string getDisplayName() const { return {}; }
    [[nodiscard]] virtual bool isMaximized() const { return false; }
    virtual bool maximize() { return false; }
    virtual bool restoreFromMaximize() { return false; }
    [[nodiscard]] virtual NativeWindowSafeArea getSafeArea() const { return {}; }
    virtual bool getBordersSize(int& top, int& left, int& bottom, int& right) const
    {
        (void)top;
        (void)left;
        (void)bottom;
        (void)right;
        return false;
    }

    // Re-declared pure virtual, not inherited: a surface that cannot make a
    // Vulkan surface still has to say so rather than silently answer false.
#if USE_VULKAN
    bool onCreateVkSurface(VkInstance instance, VkSurfaceKHR *surface) override = 0;
    void onDestroyVkSurface(VkInstance instance, VkSurfaceKHR *surface) override = 0;
    std::vector<const char *> onGetVkInstanceExtensions() override = 0;
#endif
};

/// SDL-backed concrete native window plus Vulkan surface hooks. Process-wide
/// OS APIs (events, cursor, clipboard, sleep) live in Core/Os, not here.
class YA_RHI_API SDLNativeWindow final : public INativeWindow
{
    NativeWindowHitTestFn _hitTest         = nullptr;
    void*                 _hitTestUserdata = nullptr;

    /// What this window was created from, so recreateForAPI can rebuild it for
    /// another render API without the caller repeating the description.
    WindowCreateInfo _createInfo;

  public:
    SDLNativeWindow() = default;
    ~SDLNativeWindow() override;

    bool init() override;
    void destroy() override;
    bool recreate(const WindowCreateInfo &ci) override;
    bool recreateForAPI(ERenderAPI::T api) override;
    void setTitle(const std::string &title) override;
    bool setIcon(const std::string& path) override;
    [[nodiscard]] uint32_t getWindowID() const override;

    void getWindowSize(int &width, int &height) override;
    void getDrawableSize(int &width, int &height) override;
    [[nodiscard]] bool isMinimized() const override;
    bool minimize() override;
    bool restoreFromMinimize() override;
    [[nodiscard]] bool isHidden() const override;
    bool hide() override;
    bool show() override;
    bool setWindowSize(int width, int height) override;
    bool setMinimumSize(int width, int height) override;
    bool getWindowPosition(int& x, int& y) const override;
    bool setWindowPosition(int x, int y) override;
    [[nodiscard]] int getDisplayIndex() const override;
    [[nodiscard]] std::string getDisplayName() const override;
    [[nodiscard]] bool isMaximized() const override;
    bool maximize() override;
    bool restoreFromMaximize() override;
    [[nodiscard]] NativeWindowSafeArea getSafeArea() const override;
    bool getBordersSize(int& top, int& left, int& bottom, int& right) const override;

    bool startTextInput() override;
    bool stopTextInput() override;
    bool setMouseGrab(bool grab) override;
    bool setRelativeMouseMode(bool relative) override;
    bool setMouseConfineRect(const Rect2D* rect) override;
    bool setGlobalMouseCapture(bool capture) override;
    bool setBordered(bool bordered) override;
    bool setMousePassthrough(bool enable) override;
    bool setHitTest(NativeWindowHitTestFn fn, void* userdata) override;
    [[nodiscard]] ENativeWindowHitResult invokeHitTest(float x, float y) const;

    /// Re-read the window's display content scale. Called at create time and
    /// whenever the window moves to a different monitor (Qt's per-monitor DPI
    /// trap: a stale scale makes text blurry or tiny after dragging screens).
    void refreshDpiScale() override;

#if USE_VULKAN
    bool onCreateVkSurface(VkInstance instance, VkSurfaceKHR *surface) override;
    void onDestroyVkSurface(VkInstance instance, VkSurfaceKHR *surface) override;
    std::vector<const char *> onGetVkInstanceExtensions() override;
#endif

    /// GL context lifecycle. The window owns the drawable, so it creates and
    /// releases the context; the backend that asked for it owns the handle.
    bool onCreateGLContext(GLContext *context) override;
    void onDestroyGLContext(GLContext context) override;
    bool onMakeCurrentGLContext(GLContext context) override;
    bool onSwapGLBuffers(GLContext context) override;
    void *onGetGLProcAddress(const char *name) override;
};
} // namespace ya
