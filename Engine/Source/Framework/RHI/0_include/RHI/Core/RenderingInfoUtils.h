#pragma once

#include "RHI/Core/CommandBuffer.h"
#include "RHI/Core/Image.h"
#include "RHI/RenderDefines.h"

namespace ya
{

/// Records a viewport covering `width` x `height` plus a matching scissor.
///
/// `bReverseY` flips the viewport vertically. The engine's colour stream is
/// vertically reversed, so a pass that writes a screen-oriented target must pass
/// true and a pass writing an independent target (shadow map, cube map, LUT) must
/// pass false -- the point of the flag is that "no flip needed" is a decision
/// someone made, not a line nobody wrote.
///
/// It lives here rather than beside either renderer because both 2D and 3D record
/// viewports and neither may depend on the other.
inline void setViewportAndScissor(ICommandBuffer& cmdBuf, uint32_t width, uint32_t height, bool bReverseY)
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
