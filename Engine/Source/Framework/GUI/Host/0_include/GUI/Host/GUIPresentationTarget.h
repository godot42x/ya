#pragma once

// ============================================================================
// GUIPresentationTarget - one imported swapchain image (+ view) used as the
// direct presentation target of a standalone GUI app (gui-app-bootstrap
// Phase 1).
//
// The swapchain images are imported as renderable images with
// finalLayout = PresentSrcKHR and wrapped in an ImageResource so the compose
// pass consumes the same contract as every other UI target. Ownership stays
// with the GUI app host; rebuildPresentationResources() releases and
// recreates the whole set at frame boundaries after swapchain recreation.
// ============================================================================

#include "GUI/Compose/GUIRenderSurface.h"

#include <memory>
#include <vector>

namespace ya
{

struct IRender;
struct IRenderSurfaceContext;

/// One imported swapchain image wrapped as an external GUI render surface.
struct GUIPresentationTarget final
{
    /// Rebuild `outTargets` from the current swapchain (clears it first).
    /// Called at startup and after every swapchain recreation (resize /
    /// restore); the caller must have waited for in-flight work first.
    static bool buildAll(IRender&                                                 render,
                         IRenderSurfaceContext&                                   surface,
                         const char*                                              labelPrefix,
                         std::vector<std::shared_ptr<GUIPresentationTarget>>& outTargets);

    std::shared_ptr<GUIRenderSurface> renderSurface;
};

} // namespace ya
