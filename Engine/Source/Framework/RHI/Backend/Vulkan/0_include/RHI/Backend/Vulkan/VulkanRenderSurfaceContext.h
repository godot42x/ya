#pragma once

#include "RHI/Core/RenderSurfaceContext.h"
#include "RHI/Backend/Vulkan/VulkanSwapChain.h"
#include "RHI/RenderDefines.h"

#include <memory>
#include <vector>
#include <vulkan/vulkan.h>

namespace ya
{

class CommandBuffer;
struct VulkanRender;

struct YA_RHI_VULKAN_API VulkanRenderSurfaceContext final : IRenderSurfaceContext
{
    VulkanRender*  _render       = nullptr;
    INativePresentationSurface* _presentationSurface = nullptr;
    VkSurfaceKHR   _surface      = VK_NULL_HANDLE;
    bool           _bOwnsSurface = true;
    std::string    _debugLabel        = "Surface";

    std::unique_ptr<VulkanSwapChain> _swapChain;

    /// This surface's acquire ring depth == the device's frames in flight: the
    /// device owns how many frames may overlap, a window does not.
    static constexpr uint32_t flightFrameSize = kFramesInFlight;
    /// Empty submit after present, so recreate/destroy can wait THIS
    /// surface's last present without `vkQueueWaitIdle` on the shared queue.
    static constexpr uint32_t presentCompleteFenceCount = 2;
    uint32_t currentFrameIdx = 0;
    uint32_t presentCompleteFenceIdx = 0;
    /// Acquire semaphore: one per flight slot. It is signaled by `acquire` and
    /// waited by the SAME frame's submission, which the device frame fence
    /// retires before the slot is reused -- so a slot's semaphore is never
    /// still in use when it is signaled again.
    std::vector<VkSemaphore>  frameImageAvailableSemaphores;
    std::vector<VkFence>      presentCompleteFences;
    /// Render-finished ring: one per SWAPCHAIN IMAGE, indexed by the acquired
    /// image index -- NOT per flight slot. Restores the fix in d374c0e49
    /// ("use per-swapchain-image render-finished semaphores"), which never
    /// reached this line. A binary semaphore a present waits may still be
    /// pending when the CPU runs ahead and acquires a DIFFERENT image; the
    /// spec only guarantees it is retired once that SAME image is re-acquired.
    /// A slot-indexed ring re-signals it with a different image and triggers
    /// VUID-vkQueueSubmit-pSignalSemaphores-00067 ("may still be in use by
    /// VkSwapchainKHR ... image N was presented but was not re-acquired").
    /// Indexing by the acquired image ties the semaphore's lifetime to that
    /// image's acquire -> submit -> present.
    std::vector<VkSemaphore>  imageSubmittedSignalSemaphores;
    /// The swapchain image this frame acquired and will present (set by
    /// `acquire`); the no-argument accessor answers with its semaphore.
    uint32_t currentImageIndex = 0;
    /// Swapchain the present-semaphore ring was built for. A recreate changes
    /// this handle, which is when the per-image ring is rebuilt.
    VkSwapchainKHR presentSemaphoreSwapchain = VK_NULL_HANDLE;
    std::shared_ptr<CommandBuffer> _scratchPresentCmd;

    ~VulkanRenderSurfaceContext() override;

    /// Window registered after device creation: create and own a
    /// `VkSurfaceKHR`, then swapchain + sync.
    [[nodiscard]] bool init(VulkanRender* render, INativePresentationSurface& window, const SwapchainCreateInfo& swapchainCI);

    /// Startup window: the device already created `surface` (before device
    /// pick, because present support is what the queue plan came from), so the
    /// context presents through it without owning it.
    [[nodiscard]] bool adoptStartupSurface(VulkanRender*           render,
                                           INativePresentationSurface& window,
                                           VkSurfaceKHR            surface,
                                           const SwapchainCreateInfo& swapchainCI);

    void waitInFlight() override;
    void waitAllPresentCompleteFences();
    void signalPresentComplete();
    [[nodiscard]] bool prepareSwapchainForAcquire();
    [[nodiscard]] bool acquire(int32_t* imageIndex);
    void               advanceFrame() { currentFrameIdx = (currentFrameIdx + 1) % flightFrameSize; }

    [[nodiscard]] INativePresentationSurface* getSurface() const override { return _presentationSurface; }
    [[nodiscard]] ISwapchain*    getSwapchain() const override { return _swapChain.get(); }
    bool buildPresentationImages(
        IRenderResourceFactory& factory,
        const char* labelPrefix,
        std::vector<std::shared_ptr<ImageResource>>& outImages) override;
    [[nodiscard]] bool           isPresentable() const override;

    bool begin(int32_t* imageIndex) override;
    FPresentResult present(int32_t imageIndex) override;
    [[nodiscard]] CommandBuffer* presentFallbackCommand(uint32_t imageIndex) override;
    void requestRecreate() override;

    [[nodiscard]] void*    getCurrentImageAvailableSemaphore() override;
    [[nodiscard]] void*    getRenderFinishedSemaphore() override;

  private:
    [[nodiscard]] bool queryPresentSupport() const;
    [[nodiscard]] bool createSwapchainAndSync(const SwapchainCreateInfo& swapchainCI, bool bRequireImages);
    void               createSyncResources();
    /// (Re)build the per-swapchain-image render-finished semaphores when the
    /// swapchain handle or its image count changed; a no-op otherwise.
    [[nodiscard]] bool ensurePresentSemaphores();
    void               releaseSyncResources();
    void               recordPresentBarrier(VkCommandBuffer commandBuffer, uint32_t imageIndex) const;
};

} // namespace ya
