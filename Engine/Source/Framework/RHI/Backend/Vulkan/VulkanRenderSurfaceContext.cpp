#include "RHI/Backend/Vulkan/VulkanRenderSurfaceContext.h"

#include "RHI/Core/CommandBuffer.h"
#include "RHI/Core/ImageResource.h"
#include "RHI/Core/RenderResourceFactory.h"
#include "RHI/NativeWindow.h"
#include "RHI/Backend/Vulkan/VulkanCommandSink.h"
#include "RHI/Backend/Vulkan/VulkanRender.h"
#include "RHI/Backend/Vulkan/VulkanQueue.h"

#include "Core/Log.h"
#include "Core/Profiling/Instrumentor.h"
#include "Core/Profiling/PerfKeys.h"
#include "Core/Profiling/PerfState.h"
#include "RHI/Backend/Vulkan/VulkanUtils.h"

#include <format>

namespace ya
{

namespace
{

constexpr uint64_t kFenceTimeout = UINT64_MAX;

} // namespace

bool VulkanRenderSurfaceContext::buildPresentationImages(
    IRenderResourceFactory& factory,
    const char* labelPrefix,
    std::vector<std::shared_ptr<ImageResource>>& outImages)
{
    outImages.clear();
    if (!_swapChain) {
        return false;
    }

    const char* prefix = labelPrefix ? labelPrefix : "Presentation";
    outImages.reserve(_swapChain->getImageCount());
    for (uint32_t i = 0; i < _swapChain->getImageCount(); ++i) {
        const std::string label = std::format("{}_Presentation_{}", prefix, i);
        auto importedImage = factory.importImage(ImportedImageDesc{
            .label         = label,
            .nativeHandle  = static_cast<void*>(_swapChain->getVkImages().at(i)),
            .format        = _swapChain->getFormat(),
            .usage         = static_cast<EImageUsage::T>(EImageUsage::ColorAttachment | EImageUsage::TransferSrc),
            .extent        = {.width = _swapChain->getExtent().width,
                              .height = _swapChain->getExtent().height,
                              .depth = 1},
            .initialLayout = EImageLayout::Undefined,
            .finalLayout   = EImageLayout::PresentSrcKHR,
        });
        if (!importedImage) {
            outImages.clear();
            return false;
        }
        auto imageView = factory.createImageView(
            importedImage,
            ImageViewCreateInfo{
                .label          = std::format("{}_Presentation_{}_View", prefix, i),
                .viewType       = EImageViewType::View2D,
                .aspectFlags    = EImageAspect::Color,
                .baseMipLevel   = 0,
                .levelCount     = 1,
                .baseArrayLayer = 0,
                .layerCount     = 1,
            });
        if (!imageView) {
            outImages.clear();
            return false;
        }

        auto resource = std::make_shared<ImageResource>();
        resource->label      = label;
        resource->desc.image = ImageCreateInfo{
            .label         = label,
            .format        = _swapChain->getFormat(),
            .extent        = {.width = _swapChain->getExtent().width,
                              .height = _swapChain->getExtent().height,
                              .depth = 1},
            .mipLevels     = 1,
            .arrayLayers   = 1,
            .samples       = ESampleCount::Sample_1,
            .usage         = static_cast<EImageUsage::T>(EImageUsage::ColorAttachment | EImageUsage::TransferSrc),
            .initialLayout = EImageLayout::Undefined,
        };
        resource->desc.defaultView = ImageViewCreateInfo{
            .label          = std::format("{}_Presentation_{}_View", prefix, i),
            .viewType       = EImageViewType::View2D,
            .aspectFlags    = EImageAspect::Color,
            .baseMipLevel   = 0,
            .levelCount     = 1,
            .baseArrayLayer = 0,
            .layerCount     = 1,
        };
        resource->image       = std::move(importedImage);
        resource->defaultView = std::move(imageView);
        outImages.push_back(std::move(resource));
    }
    return !outImages.empty();
}

VulkanRenderSurfaceContext::~VulkanRenderSurfaceContext()
{
    if (!_render || _render->getDevice() == VK_NULL_HANDLE) {
        _scratchPresentCmd.reset();
        _swapChain.reset();
        return;
    }

    waitInFlight();

    _scratchPresentCmd.reset();
    releaseSyncResources();
    _swapChain.reset();

    if (_bOwnsSurface && _surface != VK_NULL_HANDLE && _presentationSurface) {
        _presentationSurface->onDestroyVkSurface(_render->getInstance(), &_surface);
        _surface = VK_NULL_HANDLE;
    }
}

bool VulkanRenderSurfaceContext::queryPresentSupport() const
{
    VkBool32 presentSupported = VK_FALSE;
    const uint32_t presentFamily = static_cast<uint32_t>(_render->getPresentQueueFamilyInfo().queueFamilyIndex);
    vkGetPhysicalDeviceSurfaceSupportKHR(
        _render->getPhysicalDevice(),
        presentFamily,
        _surface,
        &presentSupported);
    if (presentSupported) {
        return true;
    }

    const uint32_t graphicsFamily = static_cast<uint32_t>(_render->getGraphicsQueueFamilyInfo().queueFamilyIndex);
    if (graphicsFamily == presentFamily) {
        return false;
    }
    vkGetPhysicalDeviceSurfaceSupportKHR(
        _render->getPhysicalDevice(),
        graphicsFamily,
        _surface,
        &presentSupported);
    return presentSupported == VK_TRUE;
}

void VulkanRenderSurfaceContext::createSyncResources()
{
    releaseSyncResources();

    VkSemaphoreCreateInfo semaphoreInfo{
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,
        .pNext = nullptr,
        .flags = 0,
    };

    frameImageAvailableSemaphores.resize(flightFrameSize);
    presentCompleteFences.resize(presentCompleteFenceCount);
    presentCompleteFenceIdx = 0;
    // The render-finished ring is per swapchain image, sized from the
    // swapchain that `createSwapchainAndSync` has just built.
    presentSemaphoreSwapchain = VK_NULL_HANDLE;
    if (!ensurePresentSemaphores()) {
        YA_CORE_ERROR("{}: failed to create render-finished semaphores", _debugLabel);
    }

    for (uint32_t i = 0; i < flightFrameSize; ++i) {
        VkResult ret = vkCreateSemaphore(_render->getDevice(), &semaphoreInfo, nullptr, &frameImageAvailableSemaphores[i]);
        YA_CORE_ASSERT(ret == VK_SUCCESS, "Failed to create {} image-available semaphore", _debugLabel);
        _render->setDebugObjectName(VK_OBJECT_TYPE_SEMAPHORE,
                                    frameImageAvailableSemaphores[i],
                                    std::format("{}_ImageAvailableSemaphore_{}", _debugLabel, i).c_str());
    }

    VkFenceCreateInfo fenceInfo{
        .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO,
        .pNext = nullptr,
        .flags = VK_FENCE_CREATE_SIGNALED_BIT,
    };
    for (uint32_t i = 0; i < presentCompleteFenceCount; ++i) {
        const VkResult ret = vkCreateFence(_render->getDevice(), &fenceInfo, nullptr, &presentCompleteFences[i]);
        YA_CORE_ASSERT(ret == VK_SUCCESS, "Failed to create {} present-complete fence", _debugLabel);
        _render->setDebugObjectName(VK_OBJECT_TYPE_FENCE,
                                    presentCompleteFences[i],
                                    std::format("{}_PresentCompleteFence_{}", _debugLabel, i).c_str());
    }
}

bool VulkanRenderSurfaceContext::ensurePresentSemaphores()
{
    const VkSwapchainKHR swapchain  = _swapChain ? _swapChain->getVkHandle() : VK_NULL_HANDLE;
    const uint32_t       imageCount = _swapChain ? _swapChain->getImageCount() : 0;
    if (swapchain == presentSemaphoreSwapchain && imageSubmittedSignalSemaphores.size() == imageCount) {
        return true;
    }

    // A different handle (or a different image count) means the swapchain was
    // recreated. Its previous presentations are retired before that recreate
    // (`prepareSwapchainForAcquire` / the out-of-date path in `acquire` wait
    // this surface's present-complete fences first), so the old ring can go.
    for (VkSemaphore semaphore : imageSubmittedSignalSemaphores) {
        vkDestroySemaphore(_render->getDevice(), semaphore, _render->getAllocator());
    }
    imageSubmittedSignalSemaphores.clear();
    presentSemaphoreSwapchain = swapchain;
    if (imageCount == 0) {
        return true;
    }

    const VkSemaphoreCreateInfo semaphoreInfo{
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,
        .pNext = nullptr,
        .flags = 0,
    };
    imageSubmittedSignalSemaphores.resize(imageCount, VK_NULL_HANDLE);
    for (uint32_t i = 0; i < imageCount; ++i) {
        const VkResult ret = vkCreateSemaphore(_render->getDevice(), &semaphoreInfo, nullptr, &imageSubmittedSignalSemaphores[i]);
        if (ret != VK_SUCCESS) {
            YA_CORE_ERROR("{}: failed to create render-finished semaphore for image {}: {}", _debugLabel, i, static_cast<int32_t>(ret));
            return false;
        }
        _render->setDebugObjectName(VK_OBJECT_TYPE_SEMAPHORE,
                                    imageSubmittedSignalSemaphores[i],
                                    std::format("{}_RenderFinishedSemaphore_Image{}", _debugLabel, i).c_str());
    }
    return true;
}

void VulkanRenderSurfaceContext::releaseSyncResources()
{
    if (!_render || _render->getDevice() == VK_NULL_HANDLE) {
        frameImageAvailableSemaphores.clear();
        presentCompleteFences.clear();
        imageSubmittedSignalSemaphores.clear();
        presentSemaphoreSwapchain = VK_NULL_HANDLE;
        return;
    }

    for (VkSemaphore semaphore : frameImageAvailableSemaphores) {
        vkDestroySemaphore(_render->getDevice(), semaphore, _render->getAllocator());
    }
    for (VkFence fence : presentCompleteFences) {
        vkDestroyFence(_render->getDevice(), fence, _render->getAllocator());
    }
    for (VkSemaphore semaphore : imageSubmittedSignalSemaphores) {
        vkDestroySemaphore(_render->getDevice(), semaphore, _render->getAllocator());
    }
    frameImageAvailableSemaphores.clear();
    presentCompleteFences.clear();
    imageSubmittedSignalSemaphores.clear();
    presentSemaphoreSwapchain = VK_NULL_HANDLE;
}

bool VulkanRenderSurfaceContext::createSwapchainAndSync(const SwapchainCreateInfo& swapchainCI, bool bRequireImages)
{
    _swapChain = std::make_unique<VulkanSwapChain>(_render, _surface, _presentationSurface);
    if (!_swapChain->recreate(swapchainCI)) {
        YA_CORE_ERROR("{}: failed to create swapchain", _debugLabel);
        return false;
    }
    if (bRequireImages && _swapChain->getImageCount() == 0) {
        YA_CORE_ERROR("{}: swapchain has no images", _debugLabel);
        return false;
    }

    createSyncResources();
    return true;
}

bool VulkanRenderSurfaceContext::init(VulkanRender* render, INativePresentationSurface& window, const SwapchainCreateInfo& swapchainCI)
{
    YA_CORE_ASSERT(render, "VulkanRenderSurfaceContext requires a device owner");
    _render              = render;
    _presentationSurface = &window;
    _bOwnsSurface        = true;
    _debugLabel   = "Surface";

    if (!window.onCreateVkSurface(render->getInstance(), &_surface) || _surface == VK_NULL_HANDLE) {
        YA_CORE_ERROR("VulkanRenderSurfaceContext: failed to create VkSurfaceKHR");
        return false;
    }
    if (!queryPresentSupport()) {
        // The device enabled its queue plan when it was created, so this is the
        // capability answer for a window registered later -- not a rank.
        YA_CORE_ERROR("VulkanRenderSurfaceContext: the queue families this device enabled cannot present to this window");
        window.onDestroyVkSurface(render->getInstance(), &_surface);
        _surface = VK_NULL_HANDLE;
        return false;
    }

    return createSwapchainAndSync(swapchainCI, true);
}

bool VulkanRenderSurfaceContext::adoptStartupSurface(VulkanRender*              render,
                                                     INativePresentationSurface& window,
                                                     VkSurfaceKHR               surface,
                                                     const SwapchainCreateInfo& swapchainCI)
{
    YA_CORE_ASSERT(render, "VulkanRenderSurfaceContext requires a device owner");
    YA_CORE_ASSERT(surface != VK_NULL_HANDLE, "A startup surface context requires the device's VkSurfaceKHR");
    _render              = render;
    _presentationSurface = &window;
    _surface             = surface;
    _bOwnsSurface = false;
    _debugLabel   = "Surface";
    return createSwapchainAndSync(swapchainCI, false);
}

void VulkanRenderSurfaceContext::recordPresentBarrier(VkCommandBuffer commandBuffer, uint32_t imageIndex) const
{
    const VkImage image = _swapChain->getVkImages()[imageIndex];
    const VkImageMemoryBarrier barrier{
        .sType               = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .pNext               = nullptr,
        .srcAccessMask       = 0,
        .dstAccessMask       = VK_ACCESS_MEMORY_READ_BIT,
        .oldLayout           = VK_IMAGE_LAYOUT_UNDEFINED,
        .newLayout           = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image               = image,
        .subresourceRange    = {
               .aspectMask     = VK_IMAGE_ASPECT_COLOR_BIT,
               .baseMipLevel   = 0,
               .levelCount     = 1,
               .baseArrayLayer = 0,
               .layerCount     = 1,
        },
    };
    vkCmdPipelineBarrier(
        commandBuffer,
        VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
        VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
        0,
        0,
        nullptr,
        0,
        nullptr,
        1,
        &barrier);
}

void VulkanRenderSurfaceContext::waitAllPresentCompleteFences()
{
    if (presentCompleteFences.empty()) {
        return;
    }
    VK_CALL(vkWaitForFences(_render->getDevice(),
                            static_cast<uint32_t>(presentCompleteFences.size()),
                            presentCompleteFences.data(),
                            VK_TRUE,
                            kFenceTimeout));
}

void VulkanRenderSurfaceContext::waitInFlight()
{
    // The frame's own completion is the device's now (IRender::beginRecordedFrame
    // waits it). What is specific to THIS window is its presentation: this waits
    // for that, which is what a recreate or a destroy needs.
    waitAllPresentCompleteFences();
}

void VulkanRenderSurfaceContext::signalPresentComplete()
{
    if (presentCompleteFences.empty() || _render->getPresentQueues().empty()) {
        return;
    }

    VkFence fence = presentCompleteFences[presentCompleteFenceIdx];
    VK_CALL(vkWaitForFences(_render->getDevice(), 1, &fence, VK_TRUE, kFenceTimeout));
    VK_CALL(vkResetFences(_render->getDevice(), 1, &fence));
    _render->getPresentQueues()[0].submit(
        std::vector<VkCommandBuffer>{},
        {},
        {},
        fence);
    presentCompleteFenceIdx = (presentCompleteFenceIdx + 1) % presentCompleteFenceCount;
}

bool VulkanRenderSurfaceContext::prepareSwapchainForAcquire()
{
    if (_swapChain->isRecreateDirty()) {
        waitAllPresentCompleteFences();
    }

    if (!_swapChain->flushDirtyRecreateAtFrameBegin()) {
        YA_CORE_ERROR("{}: failed to apply pending swapchain recreate", _debugLabel);
        return false;
    }

    return true;
}

bool VulkanRenderSurfaceContext::acquire(int32_t* outImageIndex)
{
    YA_CORE_ASSERT(outImageIndex, "acquire requires an image index out-parameter");

    if (_swapChain->getImageSize() == 0) {
        *outImageIndex = -1;
        return true;
    }

    uint32_t imageIndex = 0;
    VkResult ret        = VK_SUCCESS;
    {
        YA_PERF_SCOPE(perf::sample::vulkanAcquire(), perf::metric::cpuTimeMs(), perf::domain::render());
        YA_PROFILE_SCOPE("acquireNextImage");
        ret = _swapChain->acquireNextImage(frameImageAvailableSemaphores[currentFrameIdx], imageIndex);
    }

    if (ret == VK_ERROR_OUT_OF_DATE_KHR) {
        YA_PROFILE_SCOPE("VK_ERROR_OUT_OF_DATE_KHR");
        waitAllPresentCompleteFences();
        if (!_swapChain->recreate(_swapChain->getCreateInfo())) {
            YA_CORE_ERROR("{}: failed to recreate swapchain", _debugLabel);
            return false;
        }
        if (_swapChain->getImageCount() == 0) {
            *outImageIndex = -1;
            return true;
        }
        // The recreate may have changed the image count; the per-image
        // render-finished ring must follow this swapchain before the acquired
        // index is used by `presentSyncOf` / `present`.
        if (!ensurePresentSemaphores()) {
            return false;
        }
        {
            YA_PERF_SCOPE(perf::sample::vulkanAcquire(), perf::metric::cpuTimeMs(), perf::domain::render());
            ret = _swapChain->acquireNextImage(frameImageAvailableSemaphores[currentFrameIdx], imageIndex);
        }
        if (ret != VK_SUCCESS && ret != VK_SUBOPTIMAL_KHR) {
            YA_CORE_ERROR("{}: failed to acquire after recreate: {}", _debugLabel, static_cast<int32_t>(ret));
            return false;
        }
        YA_CORE_ASSERT(imageIndex < _swapChain->getImageSize(),
                       "Invalid image index: {}. Swapchain image size: {}",
                       imageIndex,
                       _swapChain->getImageSize());
    }
    else if (ret != VK_SUCCESS && ret != VK_SUBOPTIMAL_KHR) {
        YA_CORE_ERROR("{}: acquire failed: {}", _debugLabel, static_cast<int32_t>(ret));
        return false;
    }

    currentImageIndex = imageIndex;
    *outImageIndex     = static_cast<int32_t>(imageIndex);
    return true;
}

bool VulkanRenderSurfaceContext::isPresentable() const
{
    if (!_presentationSurface || !_presentationSurface->isPresentable()) {
        return false;
    }
    int width  = 0;
    int height = 0;
    _presentationSurface->getWindowSize(width, height);
    if (width <= 0 || height <= 0) {
        return false;
    }
    return _swapChain && _swapChain->isSurfacePresentable();
}

void VulkanRenderSurfaceContext::requestRecreate()
{
    if (_swapChain) {
        _swapChain->requestRecreate();
    }
}

bool VulkanRenderSurfaceContext::begin(int32_t* outImageIndex)
{
    YA_PROFILE_FUNCTION();
    YA_CORE_ASSERT(outImageIndex, "begin requires an image index out-parameter");
    if (!isPresentable()) {
        *outImageIndex = -1;
        return true;
    }

    if (!prepareSwapchainForAcquire()) {
        return false;
    }
    if (!isPresentable() || _swapChain->getImageSize() == 0) {
        *outImageIndex = -1;
        return true;
    }
    // The render-finished semaphore this frame will signal belongs to the image
    // `acquire` is about to hand us, so the per-image ring must match the
    // current swapchain before that index is used.
    if (!ensurePresentSemaphores()) {
        return false;
    }
    // No fence work here: this window's own in-flight state is presentation
    // (waited by `waitInFlight`) and the frame's completion is the device's, so
    // this is only "apply pending recreate, acquire this window's next image".
    return acquire(outImageIndex);
}

CommandBuffer* VulkanRenderSurfaceContext::presentFallbackCommand(uint32_t imageIndex)
{
    // The surface's own command (it knows its swapchain image and the layout
    // present needs); the application submits it like any other command buffer.
    if (!_scratchPresentCmd) {
        std::vector<std::shared_ptr<CommandBuffer>> buffers;
        _render->allocateCommandBuffers(1, buffers);
        _scratchPresentCmd = buffers.empty() ? nullptr : buffers.front();
    }
    if (!_scratchPresentCmd) {
        YA_CORE_ERROR("{}: failed to allocate present command buffer", _debugLabel);
        return nullptr;
    }
    _scratchPresentCmd->reset();
    _scratchPresentCmd->begin(false);
    recordPresentBarrier(_scratchPresentCmd->getHandleAs<VkCommandBuffer>(), imageIndex);
    _scratchPresentCmd->end();
    return _scratchPresentCmd.get();
}

FPresentResult VulkanRenderSurfaceContext::present(int32_t imageIndex)
{
    YA_PROFILE_FUNCTION();
    if (imageIndex < 0) {
        return FPresentResult::NotAttemptedResult("the surface had no acquisition for this frame");
    }

    if (static_cast<size_t>(imageIndex) >= imageSubmittedSignalSemaphores.size()) {
        signalPresentComplete();
        advanceFrame();
        return FPresentResult::Native(EPresentOutcome::Failed, 0,
                                      "the present image index has no render-finished semaphore");
    }

    int result = VK_SUCCESS;
    {
        YA_PERF_SCOPE(perf::sample::vulkanPresent(), perf::metric::cpuTimeMs(), perf::domain::render());
        // The semaphore is the one for THIS image (see ensurePresentSemaphores):
        // its previous use was the present of the same image, which acquiring
        // the image again proves has completed.
        result = _swapChain->presentImage(
            static_cast<uint32_t>(imageIndex),
            {imageSubmittedSignalSemaphores[static_cast<size_t>(imageIndex)]});
    }

    if (result == VK_SUBOPTIMAL_KHR) {
        // Presented, but the surface asked for a rebuild: both facts matter and are kept.
        _swapChain->requestRecreate();
        signalPresentComplete();
        advanceFrame();
        return FPresentResult::Native(EPresentOutcome::Suboptimal, result,
                                      "presented with VK_SUBOPTIMAL_KHR; a recreate was requested");
    }
    if (result == VK_ERROR_OUT_OF_DATE_KHR) {
        // NOT presented, and a rebuild was requested: different from Suboptimal, never folded into it.
        _swapChain->requestRecreate();
        signalPresentComplete();
        advanceFrame();
        return FPresentResult::OutOfDateResult("VK_ERROR_OUT_OF_DATE_KHR; a recreate was requested");
    }
    if (result != VK_SUCCESS) {
        signalPresentComplete();
        advanceFrame();
        return FPresentResult::Native(EPresentOutcome::Failed, result,
                                      "the native queue rejected the present");
    }

    signalPresentComplete();
    advanceFrame();
    return FPresentResult::PresentedResult();
}

void* VulkanRenderSurfaceContext::getCurrentImageAvailableSemaphore()
{
    return frameImageAvailableSemaphores[currentFrameIdx];
}

void* VulkanRenderSurfaceContext::getRenderFinishedSemaphore()
{
    // The acquired image's own semaphore, not a flight-slot one: see
    // ensurePresentSemaphores for why reusing a slot across images is invalid.
    if (static_cast<size_t>(currentImageIndex) < imageSubmittedSignalSemaphores.size()) {
        return imageSubmittedSignalSemaphores[currentImageIndex];
    }
    return nullptr;
}

} // namespace ya
