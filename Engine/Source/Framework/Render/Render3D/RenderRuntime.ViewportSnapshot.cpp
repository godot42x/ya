#include "RHI/Core/RenderTexture.h"
#include "Render3D/RenderRuntime.h"

namespace ya
{

RenderViewportSnapshot RenderRuntime::buildViewportSnapshot(uint32_t   flightSlot,
                                                              SceneViewId viewId,
                                                              Scene*      inspectScene) const
{
    RenderViewportSnapshot snapshot;
    snapshot.bForwardPipeline       = (_pipelineCoordinator.getRenderPipeline() == ERenderPipeline::Forward);
    snapshot.bPostprocessingEnabled = isGradingEnabled();
    if (const auto* output = getViewOutput(flightSlot, viewId)) {
        snapshot.viewportImageOwner = output->displayImage();
        snapshot.viewDepthOwner = output->depth;
        snapshot.entityIdImageOwner = output->entityId;
    }
    snapshot.viewportImageView = snapshot.viewportImageOwner && snapshot.viewportImageOwner->getImageView()
                                     ? snapshot.viewportImageOwner->getImageView()
                                     : nullptr;

    // Nobody is looking this frame: the debug path stops here. No handles are
    // resolved, no slot list is described, and the snapshot carries an empty
    // catalog -- which is the answer for a panel that is not showing anyway.
    if (!_bDebugCaptureRequested) {
        return snapshot;
    }

    // One resolved input for both: the catalog (metadata, cached by digest) and
    // the images the panel uploads. Resolving here keeps the builder a pure
    // function of handles -- it never asks the renderer which pipeline ran.
    const ViewportDebugCatalogInput debugInput =
        makeViewportDebugCatalogInput(flightSlot, viewId, inspectScene);

    // Both halves come from the cache: an unchanged frame keeps the labels and
    // the image list it already had instead of describing the slots again.
    const ViewportDebugCatalogCache::Entry& entry = _viewportDebugCache.get(debugInput);
    snapshot.debugCatalog = entry.catalog;
    snapshot.debugImages  = entry.images;
    return snapshot;
}

} // namespace ya
