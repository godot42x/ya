#pragma once

#include "RHI/Core/CommandBuffer.h"
#include "RHI/Core/Image.h"
#include "RHI/RenderDefines.h"

namespace ya
{

// ── The one screen-space convention ───────────────────────────────────────
//
// Two different questions used to travel as one bool, and the same value answered
// them wrongly for one of the groups:
//
//  * a scene pass rasterizes vertices that carry their own uv, into a target the
//    backend stores top-row-first -- whether that needs a flipped viewport is a
//    property of the backend's framebuffer origin;
//  * a fullscreen pass derives its uv from the clip position and then samples
//    targets written the same way -- it must NOT flip, or the uv and the write
//    land on rows one apart and every sample reads its mirror.
//
// So the flip is not a setting, not a per-pass argument and not a per-stage flag.
// The call says which of the two a pass is, and this header owns the answer.

/// The colour stream is rasterized bottom-up on this backend.
///
/// Vulkan's framebuffer origin is the top-left while NDC +y points up, so a
/// screen-oriented target needs a negative-height viewport. This is the only place
/// that states it; a backend with a bottom-left origin would say false here.
inline constexpr bool kColorStreamVerticallyFlipped = true;

/// Records a viewport and its matching scissor. Prefer the three named entries
/// below: they carry why the direction is what it is.
inline void setViewportAndScissor(CommandBuffer& cmdBuf, uint32_t width, uint32_t height, bool bReverseY)
{
    float viewportY      = 0.0f;
    float viewportHeight = static_cast<float>(height);
    if (bReverseY) {
        viewportY      = static_cast<float>(height);
        viewportHeight = -static_cast<float>(height);
    }
    cmdBuf.setViewport(0.0f, viewportY, static_cast<float>(width), viewportHeight, 0.0f, 1.0f);
    cmdBuf.setScissor(0, 0, width, height);
}

/// 3D scene geometry: the camera projection already states GL's Y-up clip space, so this
/// viewport must not reverse it. The colour-stream direction is for screen-space content.
inline void setSceneViewport(CommandBuffer& cmdBuf, uint32_t width, uint32_t height)
{
    setViewportAndScissor(cmdBuf, width, height, false);
}

/// Screen-space geometry: its projection is authored bottom-up, so the colour-stream
/// direction applies here.
inline void setGeometryViewport(CommandBuffer& cmdBuf, uint32_t width, uint32_t height)
{
    setViewportAndScissor(cmdBuf, width, height, kColorStreamVerticallyFlipped);
}

/// One fullscreen triangle whose uv is derived from the clip position and then used
/// to sample targets written the same way: no flip, by construction.
inline void setFullscreenViewport(CommandBuffer& cmdBuf, uint32_t width, uint32_t height)
{
    setViewportAndScissor(cmdBuf, width, height, false);
}

/// A target that is not screen-oriented at all: shadow map, cube face, LUT.
inline void setOffscreenViewport(CommandBuffer& cmdBuf, uint32_t width, uint32_t height)
{
    setViewportAndScissor(cmdBuf, width, height, false);
}

inline bool tryResolveRenderAttachmentSubresourceRange(const RenderAttachment& attachment, ImageSubresourceRange& outRange)
{
    if (attachment.bHasSubresourceRange) {
        outRange = ImageSubresourceRange{
            .aspectMask     = static_cast<EImageAspect::T>(attachment.subresourceAspectMask),
            .baseMipLevel   = attachment.subresourceBaseMipLevel,
            .levelCount     = attachment.subresourceLevelCount,
            .baseArrayLayer = attachment.subresourceBaseArrayLayer,
            .layerCount     = attachment.subresourceLayerCount,
        };
        return true;
    }

    if (!attachment.imageView) {
        return false;
    }

    outRange = attachment.imageView->getSubresourceRange();
    return true;
}

inline RenderAttachment makeRenderAttachment(
    IImageView*           imageView,
    EAttachmentLoadOp::T  loadOp,
    EAttachmentStoreOp::T storeOp,
    EImageLayout::T       initialLayout,
    EImageLayout::T       finalLayout,
    ClearValue            clearValue = {})
{
    RenderAttachment attachment{
        .image         = imageView ? const_cast<IImage*>(imageView->getImage()) : nullptr,
        .imageView     = imageView,
        .loadOp        = loadOp,
        .storeOp       = storeOp,
        .clearValue    = clearValue,
        .initialLayout = initialLayout,
        .finalLayout   = finalLayout,
    };

    ImageSubresourceRange range{};
    if (tryResolveRenderAttachmentSubresourceRange(attachment, range)) {
        attachment.subresourceAspectMask     = range.aspectMask;
        attachment.subresourceBaseMipLevel   = range.baseMipLevel;
        attachment.subresourceLevelCount     = range.levelCount;
        attachment.subresourceBaseArrayLayer = range.baseArrayLayer;
        attachment.subresourceLayerCount     = range.layerCount;
        attachment.bHasSubresourceRange      = true;
    }

    return attachment;
}

inline bool renderAttachmentMatchesImageViewImage(const RenderAttachment& attachment)
{
    return !attachment.image || !attachment.imageView || attachment.imageView->getImage() == attachment.image;
}

} // namespace ya
