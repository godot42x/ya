#pragma once

#include "GUI/Host/GUIPresentationTarget.h"
#include "Render2D/ScreenDraw.h"
#include "GUI/Widgets/UIFrameSnapshot.h"
#include "RHI/Core/PresentFrame.h"

#include <cstdint>
#include <cstddef>
#include <functional>
#include <memory>
#include <vector>

namespace ya
{

struct IRender;
struct IRenderSurfaceContext;
struct ICommandBuffer;
class GUIRenderSurface;
struct ISwapchain;

/// Per-surface display compose resources for one extra (or reusable) GUI window.
/// Does not own the `IRender` device.
struct FGUISurfacePresentResources
{
    IRender*               render  = nullptr;
    IRenderSurfaceContext* present = nullptr;
    std::vector<std::shared_ptr<ICommandBuffer>>       commandBuffers;
    std::vector<std::shared_ptr<GUIPresentationTarget>> presentationTargets;
    void*    cachedSwapchainHandle = nullptr;
    Extent2D cachedSwapchainExtent{};
};

void rebuildGuiSurfacePresentation(FGUISurfacePresentResources& resources,
                                   const char*                  labelPrefix,
                                   bool                         bWaitForGpu);

/// The recording facts a window's own present contributions run against: the
/// per-image command buffer is open, the surface's clear + UI compose are
/// already recorded, and end/submit have not run.
struct FGUIPresentExtensionContext
{
    ICommandBuffer&   cmdBuf;
    GUIRenderSurface& presentedSurface;
    ISwapchain&       swapchain;
    Extent2D          presentExtent;
};

/// Record this window's content for the image the APPLICATION acquired.
///
/// The acquire token is an argument, not a swapchain query: acquire and submit
/// belong to the caller (see `FPresentableSurface`), so this only draws the
/// window's content into the image it was handed and returns the command buffer
/// it recorded into. Null when this window has nothing to record for that image
/// (minimized, stale swapchain, out-of-range index, invalid target).
///
/// Serial Render2D session: one recorder per surface, not shared across windows
/// -- two windows recording in one frame need two recorders.
[[nodiscard]] ICommandBuffer* recordGuiSnapshotInto(FGUISurfacePresentResources&  resources,
                                                    const UIFrameSnapshot&        snapshot,
                                                    Extent2D                      logicalExtent,
                                                    ScreenDrawRecorder&           recorder,
                                                    int32_t                       imageIndex,
                                                    const std::function<void(const FGUIPresentExtensionContext&, ScreenDrawList&)>& composeExtra = {},
                                                    const std::function<void(const FGUIPresentExtensionContext&)>& preSubmit    = {},
                                                    bool                          bWriteFrameGpuTiming = false);

/// Acquire and record this window's snapshot into `submission` -- the path for
/// a host that owns its own frame (the standalone GUI app, the manager's
/// `renderAll`). The editor's windows do NOT use it: their acquire and their
/// submission belong to the application, which hands the token to
/// `recordGuiSnapshotInto`. Does not submit or present either way; the frame
/// that owns the submission presents every window it acquired, once. Skips when
/// unpresentable.
///
/// The one record sequence for every GUI window, main or extra. A window adds
/// its own content at two named points, both optional and both receiving
/// `FGUIPresentExtensionContext`:
/// - `composeExtra` records inside the surface's compose pass (overlays); it
///   receives the list the compose builds so overlays append to it;
/// - `preSubmit` records after the compose pass and before the command buffer
///   ends -- anything that must land in the same submission (readback copies).
void recordGuiSnapshot(FGUISurfacePresentResources&  resources,
                       const UIFrameSnapshot&        snapshot,
                       Extent2D                      logicalExtent,
                       ScreenDrawRecorder&           recorder,
                       bool                          bMinimized,
                       bool&                         bSwapchainRecreatePending,
                       FFrameSubmission&             submission,
                       const std::function<void(const FGUIPresentExtensionContext&, ScreenDrawList&)>& composeExtra = {},
                       const std::function<void(const FGUIPresentExtensionContext&)>& preSubmit    = {},
                       bool bWriteFrameGpuTiming = false);

[[nodiscard]] inline bool guiPresentationIndexValid(int32_t imageIndex,
                                                    size_t  targetCount,
                                                    size_t  commandBufferCount)
{
    return imageIndex >= 0 &&
           static_cast<size_t>(imageIndex) < targetCount &&
           static_cast<size_t>(imageIndex) < commandBufferCount;
}

} // namespace ya
