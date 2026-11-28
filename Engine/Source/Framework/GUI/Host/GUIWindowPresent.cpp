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

CommandBuffer* recordGuiSnapshotInto(FGUISurfacePresentResources&  resources,
                                      const UIFrameSnapshot&        snapshot,
                                      Extent2D                      logicalExtent,
                                      ScreenDrawRecorder&           recorder,
                                      int32_t                       imageIndex,
                                      const std::function<void(const FGUIPresentExtensionContext&, ScreenDrawList&)>& composeExtra,
                                      const std::function<void(const FGUIPresentExtensionContext&)>& preSubmit,
                                      bool                          bWriteFrameGpuTiming)
{
    if (!resources.render || !resources.present || imageIndex < 0) {
        return nullptr;
    }

    // The swapchain this window marked stale is rebuilt BEFORE its acquired image
    // is written: the caller acquired that image, so the rebuild cannot wait for
    // another frame the way an independent host could.
    ISwapchain* swapchain = resources.present->getSwapchain();
    if (!swapchain) {
        return nullptr;
    }
    const Extent2D swapchainExtent = swapchain->getExtent();
    if (swapchain->getHandle() != resources.cachedSwapchainHandle ||
        swapchain->getImageCount() != resources.presentationTargets.size() ||
        swapchainExtent.width != resources.cachedSwapchainExtent.width ||
        swapchainExtent.height != resources.cachedSwapchainExtent.height) {
        rebuildGuiSurfacePresentation(resources, "GUIExtra", /*bWaitForGpu=*/false);
        swapchain = resources.present->getSwapchain();
        if (!swapchain) {
            return nullptr;
        }
    }
    if (!guiPresentationIndexValid(imageIndex, resources.presentationTargets.size(),
                                   resources.commandBuffers.size())) {
        YA_CORE_ERROR("GUI extra present: image index {} out of range", imageIndex);
        return nullptr;
    }

    const auto& presentation = resources.presentationTargets[static_cast<size_t>(imageIndex)];
    if (!presentation || !presentation->renderSurface || !presentation->renderSurface->isValid()) {
        YA_CORE_ERROR("GUI extra present: presentation surface {} is invalid", imageIndex);
        return nullptr;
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
    CommandBuffer* recorded = recordGuiSnapshotToSurface(
        *resources.render,
        *renderSurface,
        *cmdBuf,
        snapshot,
        logicalExtent,
        recorder,
        glm::vec4(0.05f, 0.06f, 0.07f, 1.0f),
        composeExtra
            ? [&extensionContext, &composeExtra](ScreenDrawList& list) { composeExtra(extensionContext, list); }
            : std::function<void(ScreenDrawList&)>{});
    (void)recorded;
    if (preSubmit) {
        preSubmit(extensionContext);
    }
    if (bWriteFrameGpuTiming) {
        // The timestamp goes straight into the native buffer, so inject the recording first.
        cmdBuf->executeAll();
        resources.render->endFrameGpuTiming(cmdBuf.get());
    }
    cmdBuf->end();
    return cmdBuf.get();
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

    // The standalone host owns this frame: it acquires its own image and adds its
    // own sync pair. The editor's windows take the other door
    // (recordGuiSnapshotInto) because their acquire belongs to the application.
    FPresentFrame presentFrame{.surface = resources.present};
    if (!acquirePresentFrame(presentFrame)) {
        return;
    }
    if (!presentFrame.acquired()) {
        (void)submission.add(presentFrame, {});
        return;
    }

    CommandBuffer* cmdBuf = recordGuiSnapshotInto(resources,
                                                   snapshot,
                                                   logicalExtent,
                                                   recorder,
                                                   presentFrame.imageIndex,
                                                   composeExtra,
                                                   preSubmit,
                                                   bWriteFrameGpuTiming);
    std::vector<void*> commands;
    if (cmdBuf) {
        commands.push_back(cmdBuf->getHandle());
    }
    // An acquired image with nothing recorded still joins the submission: the
    // surface's own legalizing command keeps it presentable.
    (void)submission.add(presentFrame, std::move(commands));
}

} // namespace ya
