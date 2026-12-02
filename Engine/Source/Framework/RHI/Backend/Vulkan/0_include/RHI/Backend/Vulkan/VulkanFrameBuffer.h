
#pragma once

#include "RHI/Backend/Vulkan/VulkanImageView.h"
#include "RHI/Backend/Vulkan/VulkanRender.h"
#include "RHI/Core/FrameBuffer.h"
#include "RHI/Backend/Vulkan/VulkanImage.h"
#include <vulkan/vulkan.h>

namespace ya
{

struct YA_RHI_BACKEND_API VulkanFrameBuffer : public IFrameBuffer
{
    // TODO: replace render with logicalDevice if without other sub access
    VulkanRender* render{};
    uint32_t      _width{};
    uint32_t      _height{};
    uint32_t      _maxLayerCount{1};

    // renderpass api optional
    VkFramebuffer _framebuffer = VK_NULL_HANDLE;

    VulkanFrameBuffer(VulkanRender* inRender) { render = inRender; }
    virtual ~VulkanFrameBuffer()
    {
        clean();
    }

    bool begin(CommandBuffer* commandBuffer) override { return true; }
    bool end(CommandBuffer* commandBuffer) override { return true; }

    bool onRecreate(const FrameBufferCreateInfo& ci) override;
    void clean();

    // IFrameBuffer interface
    [[nodiscard]] Extent2D getExtent() const override { return {.width = _width, .height = _height}; }

    // Vulkan-specific accessor
    [[nodiscard]] void*         getHandle() const override { return static_cast<void*>(_framebuffer); }
    [[nodiscard]] VkFramebuffer getVkHandle() const { return _framebuffer; }

  private:

    std::shared_ptr<ImageResource> createAttachmentResource(const stdptr<IImage>& externalImage,
                                                            const std::string&    label,
                                                            VkImageAspectFlags    aspect);

    // std::shared_ptr<Texture> createAttachmentTexture(const FrameBufferAttachmentInfo &attachInfo,
    //                                                  const std::string               &label);
};

} // namespace ya
