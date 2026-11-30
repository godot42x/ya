#pragma once

#include "GLSwapchain.h"

#include "RHI/Core/RenderSurfaceContext.h"

#include <memory>
#include <vector>

namespace ya
{

struct GLRender;
struct ImageResource;
class CommandBuffer;

/// One window's presentation on the GL device: the default framebuffer and the swap.
///
/// GL has no presentation images and no semaphores, so the "surface" half of the RHI
/// is exactly the surface's drawable plus a swap. The swapchain stays a live view of
/// that drawable (see GLSwapchain), which is why a resize needs no rebuilt object --
/// only the interval, which belongs to the context and is applied here.
///
/// Every window question goes through INativePresentationSurface: a GL backend given a
/// surface that is not a window (a tray popup, an offscreen drawable) has nothing here
/// that assumes one. The INativeWindow pointer is the RHI's own accessor, taken by
/// upcast at construction -- no RTTI, no concrete platform type.
struct YA_RHI_BACKEND_API GLRenderSurfaceContext final : IRenderSurfaceContext
{
  public:
    GLRenderSurfaceContext(GLRender& render, INativeWindow& window, const SwapchainCreateInfo& ci);
    ~GLRenderSurfaceContext() override;

    /// Applies the creation-time request (the swap interval) once the device has a
    /// current context. Separate from the constructor because a surface that cannot be
    /// presented yet is not a failure: the window may still be minimized.
    [[nodiscard]] bool init(const SwapchainCreateInfo& ci);

    [[nodiscard]] INativeWindow* getNativeWindow() const override { return _window; }
    [[nodiscard]] ISwapchain*    getSwapchain() const override
    {
        // The interface hands out a mutable swapchain from a const context, and this
        // surface owns the object: the cast does not widen access to anything else.
        return const_cast<GLSwapchain*>(&_swapchain);
    }

    /// The seam the presentation path actually talks to. Everything below is stated in
    /// terms of this, never of the window.
    [[nodiscard]] INativePresentationSurface& surface() const { return _surface; }

    bool               buildPresentationImages(IRenderResourceFactory& factory, const char* labelPrefix,
                                               std::vector<std::shared_ptr<ImageResource>>& outImages) override;
    [[nodiscard]] bool isPresentable() const override;
    void               requestRecreate() override;
    bool               begin(int32_t* imageIndex) override;
    [[nodiscard]] CommandBuffer* presentFallbackCommand(uint32_t imageIndex) override;
    bool               present(int32_t imageIndex) override;
    void               waitInFlight() override;
    [[nodiscard]] void* getCurrentImageAvailableSemaphore() override { return nullptr; }
    [[nodiscard]] void* getRenderFinishedSemaphore() override { return nullptr; }

  private:
    GLRender&                   _render;
    INativePresentationSurface& _surface;
    INativeWindow*              _window = nullptr;
    GLSwapchain                 _swapchain;
    /// What a recreate changes. Applied at the next begin(), which is the first moment
    /// a frame may legitimately present through this surface again.
    bool _bRecreate = false;
    /// The recording presentFallbackCommand answers with. Empty on GL (there is no
    /// layout to transition), but it is a real recording of this device's one command
    /// path, and the frame's own submission still carries it -- there is no second way
    /// to present.
    std::unique_ptr<CommandBuffer> _presentCommand;
    /// The offscreen image the compose graph writes. GL cannot attach the default
    /// framebuffer to a render graph, so this is the image `present()` blits to it.
    std::vector<std::shared_ptr<ImageResource>> _presentationImages;
    /// Last state a compose listener was told about. The drawable size changes without a
    /// swapchain object being rebuilt, so begin() is where that change becomes an event.
    Extent2D        _lastExtent{};
    EPresentMode::T _lastPresentMode = EPresentMode::FIFO;
};

} // namespace ya
