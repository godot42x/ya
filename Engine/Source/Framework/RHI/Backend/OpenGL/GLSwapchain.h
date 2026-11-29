#pragma once

#include "RHI/Core/INativePresentationSurface.h"
#include "RHI/Core/Swapchain.h"

namespace ya
{

/// The window's default framebuffer, seen as a swapchain.
///
/// GL has no swapchain object: the default framebuffer IS the presentable image
/// and the swap is the present. The front/back pair belongs to the driver, so an
/// "image" buys nothing but the token the RHI's acquire/present pair carries.
///
/// Everything this type answers is read from the surface the frame lands on, which
/// is what makes a resize free: the extent is the drawable size at the moment it is
/// asked, so no object holds a stale one. The format is the one the window was
/// created with (SDL's 8-bit RGBA colour buffer); GL negotiates nothing with a
/// drawable, so re-reading it every frame would only invent a second answer.
struct YA_RHI_BACKEND_API GLSwapchain final : ISwapchain
{
  public:
    GLSwapchain(INativePresentationSurface& surface, const SwapchainCreateInfo& ci);

    [[nodiscard]] void*           getHandle() const override { return nullptr; }
    [[nodiscard]] Extent2D        getExtent() const override;
    [[nodiscard]] EFormat::T      getFormat() const override { return EFormat::R8G8B8A8_UNORM; }
    [[nodiscard]] uint32_t        getImageCount() const override { return 2; }
    [[nodiscard]] uint32_t        getCurImageIndex() const override { return 0; }
    bool                          recreate(const SwapchainCreateInfo& ci) override;
    [[nodiscard]] bool            getVsync() const override { return _vsync; }
    void                          setVsync(bool enabled) override { _vsync = enabled; }
    void                          setPresentMode(EPresentMode::T presentMode) override;
    [[nodiscard]] EPresentMode::T getPresentMode() const override { return _presentMode; }
    [[nodiscard]] std::vector<EPresentMode::T> getAvailablePresentModes() const override;

    [[nodiscard]] INativePresentationSurface& surface() const { return _surface; }

  private:
    INativePresentationSurface& _surface;
    bool                        _vsync       = true;
    EPresentMode::T             _presentMode = EPresentMode::FIFO;
};

} // namespace ya
