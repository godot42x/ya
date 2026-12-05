#pragma once

#include "Core/Base.h"

#include "Core/Common/Types.h"
#include "Graph/RenderGraph.h"
#include "Graph/RenderGraphExecutor.h"
#include "RHI/RenderDefines.h"
#include "Render3D/Common/FrameRecordExtensions.h"
#include "Render3D/Common/SurfaceImage.h"

#include <memory>
#include <vector>

namespace ya
{

class CommandBuffer;
struct IRender;
struct IRenderSurfaceContext;
struct ISwapchain;
class FrameRecording;
struct ImageResource;
struct ISurfaceBackdropWriter;

/**
 * Composes the display: a finished image becomes what this window shows.
 *
 * It owns the surface pass and what that pass needs -- per-swapchain-image
 * executors, imported presentation images, and the host's contribution to the
 * stage (see IFrameRecordExtensions). It is not the presentation graph in the
 * abstract: it names one window's surface and writes that window's image.
 *
 * The surface pass writes a finished image and nothing else: no state, no
 * grading, no postprocess pipeline. It samples the image it is handed and
 * stretches it to the surface's extent, so the only thing it can get wrong is
 * the pairing of what it is handed with the surface it writes into -- which is
 * checked (see `findSurfaceImageMismatch`) instead of assumed. Everything that
 * decides how an image looks happens where the image is produced.
 *
 * The injected `IRenderSurfaceContext` is a present destination only. World
 * rendering stays on offscreen viewport textures; the composer never sizes
 * or formats the viewport from the swapchain. `onRecreate` rebuilds only
 * THIS surface's imported images (FG-601/602/603).
 */
struct YA_RENDER_3D_API DisplayComposer
{
    struct InitDesc
    {
        IRender*                  render  = nullptr;
        IRenderSurfaceContext*    present = nullptr;
        /// Draws the backdrop image onto the surface when the host declares the
        /// window shows it. Null is a real answer: the surface then holds only
        /// this pass's clear, which is what a host whose own content fills the
        /// window wants. The writer is a renderer-side pass, so the composer
        /// itself processes no image.
        ISurfaceBackdropWriter* backdropWriter = nullptr;
    };

    // Movable, not copyable: the presentation executors are unique_ptrs. Naming both
    // sides stops the compiler from instantiating the vector copy, which cannot work
    // for a move-only element type.
    DisplayComposer() = default;
    ~DisplayComposer() = default;
    DisplayComposer(DisplayComposer&&) noexcept = default;
    DisplayComposer& operator=(DisplayComposer&&) noexcept = default;
    DisplayComposer(const DisplayComposer&) = delete;
    DisplayComposer& operator=(const DisplayComposer&) = delete;

    void init(const InitDesc& desc);
    void shutdown();

    /// Rebuild this surface's imported swapchain images + executors.
    /// Called on init and on THIS swapchain's `onRecreate` only.
    void rebuildImages();

    /// The surface pass for one acquired swapchain image. Not view compose; does
    /// not write Camera RTs.
    ///
    /// `backdrop` is the ready image this frame's surface starts from, or an
    /// invalid one when the host's own passes (recorded through `extensions`)
    /// are the whole of the window -- then the surface keeps this pass's clear.
    /// The pass itself runs either way, so the record order does not depend on
    /// which of the two this frame is.
    ///
    /// `imageIndex` is the acquired token the plan carries: the one answer to
    /// "which of this surface's imported images this record writes", taken from
    /// the same acquire the submission's sync pair comes from. It is not
    /// re-derived from the swapchain here -- a record must never guess which
    /// image it was handed. `imageIndex < 0` means this surface is not
    /// presenting this frame, and the stage is skipped.
    ///
    /// A `backdrop` whose encoding does not survive this surface's format is
    /// refused with an error rather than written: the hardware would apply the
    /// transfer function a second time.
    ///
    /// `extensions` is the host's contribution to this stage; null when the
    /// host records nothing here. The stage order is owned here and in the
    /// coordinator, not by the caller.
    void recordDisplayCompose(const FSurfaceImage&     backdrop,
                              FrameRecording&        submission,
                              float                    deltaTime,
                              IFrameRecordExtensions*  extensions,
                              CommandBuffer*          cmdBuf,
                              int32_t                  imageIndex);

    /// Post-frame readback: which image the surface last acquired, answered by
    /// the swapchain itself. Legitimate outside the record window (automation
    /// capture, render-target catalogs); recording paths must pass the acquired
    /// token instead (see `recordDisplayCompose`).
    [[nodiscard]] std::shared_ptr<ImageResource> getCurrentPresentationImageShared() const;
    [[nodiscard]] uint32_t                     getCurrentPresentationImageIndex() const;
    [[nodiscard]] ISwapchain*                  getSwapchain() const;

  private:
    IRender*               _render  = nullptr;
    IRenderSurfaceContext* _present = nullptr;
    std::vector<std::unique_ptr<RenderGraphExecutor>> _presentationGraphExecutors;
    std::vector<std::shared_ptr<ImageResource>>       _presentationImages;
    ISurfaceBackdropWriter*                           _backdropWriter = nullptr;
};

} // namespace ya
