#include "GLSwapchain.h"

#include "Core/Log.h"

#include <algorithm>

namespace ya
{

GLSwapchain::GLSwapchain(INativePresentationSurface& surface, const SwapchainCreateInfo& ci)
    : _surface(surface), _vsync(ci.bVsync), _presentMode(ci.presentMode)
{
}

Extent2D GLSwapchain::getExtent() const
{
    int width  = 0;
    int height = 0;
    _surface.getDrawableSize(width, height);
    return Extent2D{.width  = static_cast<uint32_t>(std::max(width, 0)),
                    .height = static_cast<uint32_t>(std::max(height, 0))};
}

bool GLSwapchain::recreate(const SwapchainCreateInfo& ci)
{
    // Nothing to rebuild: the drawable belongs to the surface and the "images" are
    // the driver's front/back pair. What a recreate can change is the interval the
    // present requests, and the surface context applies it (it owns the context).
    setVsync(ci.bVsync);
    setPresentMode(ci.presentMode);
    return true;
}

void GLSwapchain::setPresentMode(EPresentMode::T presentMode)
{
    // GL exposes two presentations through the swap interval: synchronized (FIFO)
    // and immediate. MAILBOX has no equivalent -- a swap cannot replace a queued
    // image without tearing -- so it is served as FIFO and says so.
    if (presentMode == EPresentMode::Mailbox) {
        YA_CORE_INFO("GLSwapchain: MAILBOX has no GL equivalent; presenting synchronized (FIFO)");
        _presentMode = EPresentMode::FIFO;
        return;
    }
    _presentMode = presentMode;
}

std::vector<EPresentMode::T> GLSwapchain::getAvailablePresentModes() const
{
    return {EPresentMode::FIFO, EPresentMode::Immediate};
}

} // namespace ya
