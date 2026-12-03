
#pragma once

#include "RHI/Core/CommandBuffer.h"
#include "Core/Base.h"
#include "RHI/Core/ImageResource.h"
#include "RHI/Core/Texture.h"
#include "RHI/RenderDefines.h"

#include <memory>

namespace ya
{

// Forward declarations
struct IRender;
struct IRenderPass;

// /**
//  * @brief FrameBuffer attachment specification
//  */
// struct FrameBufferAttachmentInfo
// {
//     EFormat::T                     format  = EFormat::Undefined;
//     EImageUsage::T                 usage   = EImageUsage::None;
//     bool                           isDepth = false; // true for depth attachment, false for color
//     std::optional<ESampleCount::T> msaaSamples;     // Optional: MSAA sample count
// };

struct FrameBufferCreateInfo
{
    std::string label  = "None";
    uint32_t    width  = 0;
    uint32_t    height = 0;

    // Mode 1: Attachment specifications for FrameBuffer to create textures
    // std::vector<FrameBufferAttachmentInfo>   colorAttachments;
    // std::optional<FrameBufferAttachmentInfo> depthAttachment;

    // Mode 2: External images for swapchain or externally-managed attachments
    // If provided, these take precedence and will be wrapped into Textures
    std::vector<stdptr<IImage>> colorImages;
    stdptr<IImage>              depthImages;
    stdptr<IImage>              resolveImage;

    /// Which layer of each attachment this framebuffer binds. An array or cube-array image is never
    /// attached as a whole -- the layer is part of the attachment, not of the image -- so an
    /// attachment written through a view has to carry that view's layer here.
    std::vector<uint32_t> colorLayers;
    uint32_t              depthLayer = 0;

    /// Which mip level of each attachment this framebuffer binds. A pass that renders into one level
    /// of a chain (an environment cubemap's prefilter/irradiance mips) names it here; a backend that
    /// dropped it would write every level into 0 and leave the rest undefined -- the two backends then
    /// produce different chains while every recorded command looks identical.
    std::vector<uint32_t> colorMips;
    uint32_t              depthMip = 0;

    // render pass api spec
    IRenderPass* renderPass = nullptr;
};

/**
 * @brief Abstract interface for frame buffers
 * Frame buffers represent render targets with attachments
 */
struct YA_RHI_API IFrameBuffer
{
    std::string _label = "None";

    // FrameBuffer directly owns attachment images/views.
    std::vector<std::shared_ptr<ImageResource>> _colorAttachments;
    std::shared_ptr<ImageResource>              _depthAttachment;
    std::shared_ptr<ImageResource>              _resolveAttachment;

    // Legacy compatibility views for callers that still consume Texture.
    mutable std::vector<std::shared_ptr<Texture>> _colorTextures;
    mutable std::shared_ptr<Texture>              _depthTexture;
    mutable std::shared_ptr<Texture>              _resolveTexture;

    IRenderPass* _renderPass = nullptr;

    virtual ~IFrameBuffer();

    virtual Extent2D getExtent() const = 0;
    uint32_t         getWidth() const { return getExtent().width; }
    uint32_t         getHeight() const { return getExtent().height; }

    static YA_RHI_BACKEND_API stdptr<IFrameBuffer> create(IRender* render, const FrameBufferCreateInfo& createInfo);
    bool                        recreate(const FrameBufferCreateInfo& ci)
    {
        _label      = ci.label;
        _renderPass = ci.renderPass;
        return onRecreate(ci);
    }

    virtual bool begin(CommandBuffer* commandBuffer) = 0;
    virtual bool end(CommandBuffer* commandBuffer)   = 0;

    virtual bool onRecreate(const FrameBufferCreateInfo& ci) = 0;

    // renderpass api spec
    virtual void* getHandle() const = 0;
    template <typename T>
    T getHandleAs() const { return static_cast<T>(getHandle()); }

    // ===== Direct Texture Access =====

    const std::vector<std::shared_ptr<ImageResource>>& getColorAttachments() const { return _colorAttachments; }
    ImageResource*                                     getColorAttachment(uint32_t attachmentIdx) const;
    std::shared_ptr<ImageResource>                     getColorAttachmentShared(uint32_t attachmentIdx) const;
    ImageResource*                                     getDepthAttachment() const { return _depthAttachment.get(); }
    ImageResource*                                     getResolveAttachment() const { return _resolveAttachment.get(); }
    const std::shared_ptr<ImageResource>&              getDepthAttachmentShared() const { return _depthAttachment; }
    const std::shared_ptr<ImageResource>&              getResolveAttachmentShared() const { return _resolveAttachment; }

    const std::vector<std::shared_ptr<Texture>>& getColorTextures() const
    {
        if (_colorTextures.size() != _colorAttachments.size()) {
            rebuildTextureCompatCache();
        }
        return _colorTextures;
    }
    Texture*                                     getColorTexture(uint32_t attachmentIdx) const;
    Texture*                                     getDepthTexture() const;
    Texture*                                     getResolveTexture() const;


  protected:
    void clearAttachments();
    void rebuildTextureCompatCache() const;
};

} // namespace ya
