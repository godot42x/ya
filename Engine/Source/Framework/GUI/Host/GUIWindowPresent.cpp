#include "GUI/Host/GUIWindowPresent.h"

#include "GUI/Compose/GUISnapshotRecord.h"

#include "Core/Log.h"
#include "GUI/Compose/GUIRenderSurface.h"
#include "GUI/Compose/Render2DComposePass.h"
#include "RHI/Core/CommandBuffer.h"
#include "RHI/Core/PresentFrame.h"
#include "RHI/Core/RenderSurfaceContext.h"
#include "RHI/Core/Swapchain.h"
#include "RHI/Render.h"
#include "Render/Resources/FontManager.h"

#include <format>
#include <optional>

namespace ya
{

void rebuildGuiSurfacePresentation(FGUISurfacePresentResources& resources,
                                   const char*                  labelPrefix,
                                   bool                         bWaitForGpu)
{
    if (!resources.render || !resources.present) {
        return;
    }
    if (bWaitForGpu) {
        resources.present->waitInFlight();
    }
    resources.commandBuffers.clear();
    resources.presentationTargets.clear();

    ISwapchain* swapchain = resources.present->getSwapchain();
    if (!swapchain) {
        return;
    }
    resources.render->allocateCommandBuffers(swapchain->getImageCount(), resources.commandBuffers);
    if (!GUIPresentationTarget::buildAll(*resources.render,
                                         *resources.present,
                                         labelPrefix ? labelPrefix : "GUIExtra",
                                         resources.presentationTargets)) {
        resources.commandBuffers.clear();
        return;
    }
    resources.cachedSwapchainHandle = swapchain->getHandle();
    resources.cachedSwapchainExtent = swapchain->getExtent();
}

void recordGuiSnapshot(FGUISurfacePresentResources&  resources,
                       const UIFrameSnapshot&        snapshot,
                       Extent2D                      logicalExtent,
                       ScreenDrawRecorder&           recorder,
                       bool                          bMinimized,
                       bool&                         bSwapchainRecreatePending,
                       FFrameSubmission&             submission,
                       const std::function<void(const FGUIPresentExtensionContext&, ScreenDrawList&)>& composeExtra,
                       const std::function<void(const FGUIPresentExtensionContext&)>& preSubmit,
                       bool bWriteFrameGpuTiming)
{
    if (!resources.render || !resources.present) {
        return;
    }
    if (bSwapchainRecreatePending) {
        resources.present->requestRecreate();
        bSwapchainRecreatePending = false;
    }
    if (bMinimized || !resources.present->isPresentable()) {
        return;
    }

    FPresentFrame presentFrame{.surface = resources.present};
    if (!acquirePresentFrame(presentFrame)) {
        return;
    }
    if (!presentFrame.acquired()) {
        (void)submission.add(presentFrame, {});
        return;
    }
    const int32_t imageIndex = presentFrame.imageIndex;

    ISwapchain* swapchain = resources.present->getSwapchain();
    if (!swapchain) {
        (void)submission.add(presentFrame, {});
        return;
    }
    const Extent2D swapchainExtent = swapchain->getExtent();
    if (swapchain->getHandle() != resources.cachedSwapchainHandle ||
        swapchain->getImageCount() != resources.presentationTargets.size() ||
        swapchainExtent.width != resources.cachedSwapchainExtent.width ||
        swapchainExtent.height != resources.cachedSwapchainExtent.height) {
        rebuildGuiSurfacePresentation(resources, "GUIExtra", /*bWaitForGpu=*/false);
        swapchain = resources.present->getSwapchain();
        if (!swapchain) {
            (void)submission.add(presentFrame, {});
            return;
        }
    }
    if (!guiPresentationIndexValid(imageIndex, resources.presentationTargets.size(),
                                   resources.commandBuffers.size())) {
        YA_CORE_ERROR("GUI extra present: image index {} out of range", imageIndex);
        (void)submission.add(presentFrame, {});
        return;
    }

    const auto& presentation = resources.presentationTargets[static_cast<size_t>(imageIndex)];
    if (!presentation || !presentation->renderSurface || !presentation->renderSurface->isValid()) {
        YA_CORE_ERROR("GUI extra present: presentation surface {} is invalid", imageIndex);
        (void)submission.add(presentFrame, {});
        return;
    }
    const auto& renderSurface = presentation->renderSurface;
    const Extent2D presentExtent = renderSurface->getRenderImage()->getExtent();
    auto cmdBuf = resources.commandBuffers[static_cast<size_t>(imageIndex)];
    // This window's content inside the compose pass (overlays), then its
    // same-submission work before the buffer ends (readback copies). Both see
    // the same recording facts; neither is part of the sequence itself.
    const FGUIPresentExtensionContext extensionContext{
        .cmdBuf           = *cmdBuf,
        .presentedSurface = *renderSurface,
        .swapchain        = *swapchain,
        .presentExtent    = presentExtent,
    };
    ICommandBuffer* recorded = recordGuiSnapshotToSurface(
        *resources.render,
        *renderSurface,
        *cmdBuf,
        snapshot,
        logicalExtent,
        recorder,
        glm::vec4(0.05f, 0.06f, 0.07f, 1.0f),
        composeExtra ? std::function<void(ScreenDrawList&)>(
                           [&extensionContext, &composeExtra](ScreenDrawList& list)
                           { composeExtra(extensionContext, list); })
                     : std::function<void(ScreenDrawList&)>{},
        preSubmit ? std::function<void()>([&extensionContext, &preSubmit]() { preSubmit(extensionContext); })
                  : std::function<void()>{},
        bWriteFrameGpuTiming);
    (void)submission.add(presentFrame, recorded ? std::vector<void*>{recorded->getHandle()} : std::vector<void*>{});
    (void)cmdBuf;
}

} // namespace ya
