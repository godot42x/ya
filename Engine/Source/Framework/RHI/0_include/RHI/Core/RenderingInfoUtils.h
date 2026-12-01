#pragma once

#include "RHI/Core/CommandBuffer.h"
#include "RHI/Core/Image.h"
#include "RHI/RenderDefines.h"

namespace ya
{

// ── One viewport convention for every backend ────────────────────────────
//
// Image row 0 is the top of the picture and the viewport Y axis points down, on both
// backends. A pass says only which category it belongs to; the direction is a property
// of that category, fixed here as a literal, never read from the device.

namespace viewport_detail
{
/// Records a viewport and its matching scissor. A negative height anchors the rectangle at
/// its top edge, which is how "NDC +1 is the top of the picture" is expressed where the
/// window origin is bottom-left; a positive height says the same on a backend whose origin
/// is top-left. Every caller passes a literal.
inline void apply(CommandBuffer& cmdBuf, uint32_t width, uint32_t height, bool bReverseY)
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
} // namespace viewport_detail

/// 3D scene geometry: the camera projection stays Y-up on both backends.
inline void setSceneViewport(CommandBuffer& cmdBuf, uint32_t width, uint32_t height)
{
    viewport_detail::apply(cmdBuf, width, height, /*bReverseY=*/true);
}

/// Screen-space geometry: its projection is authored bottom-up.
inline void setGeometryViewport(CommandBuffer& cmdBuf, uint32_t width, uint32_t height)
{
    viewport_detail::apply(cmdBuf, width, height, /*bReverseY=*/true);
}

/// One fullscreen triangle whose uv is derived from the clip position.
inline void setFullscreenViewport(CommandBuffer& cmdBuf, uint32_t width, uint32_t height)
{
    viewport_detail::apply(cmdBuf, width, height, /*bReverseY=*/false);
}

/// A target that is not screen-oriented at all: shadow map, cube face, LUT.
inline void setOffscreenViewport(CommandBuffer& cmdBuf, uint32_t width, uint32_t height)
{
    viewport_detail::apply(cmdBuf, width, height, /*bReverseY=*/false);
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
