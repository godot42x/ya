#include "RHI/Backend/Vulkan/VulkanRenderResourceFactory.h"

#include "Core/StackTrace.h"

#include "RHI/Backend/Vulkan/VulkanBuffer.h"
#include "RHI/Backend/Vulkan/VulkanImage.h"
#include "RHI/Backend/Vulkan/VulkanImageView.h"
#include "RHI/Backend/Vulkan/VulkanRender.h"
#include "RHI/Backend/Vulkan/VulkanSampler.h"

namespace ya
{

std::shared_ptr<IBuffer> VulkanRenderResourceFactory::createBuffer(const BufferCreateInfo& desc)
{
    return VulkanBuffer::create(_render, desc);
}

std::shared_ptr<Sampler> VulkanRenderResourceFactory::createSampler(const SamplerDesc& desc)
{
    auto sampler = makeShared<VulkanSampler>(_render, desc);
    _render->trackSampler(sampler);
    return sampler;
}

std::shared_ptr<IImage> VulkanRenderResourceFactory::createImage(const ImageCreateInfo& desc)
{
    return VulkanImage::create(_render, desc);
}

std::shared_ptr<IImage> VulkanRenderResourceFactory::importImage(const ImportedImageDesc& desc)
{
    YA_CORE_ASSERT(desc.nativeHandle, "Cannot import an image with a null native handle");
    YA_CORE_ASSERT(desc.ownership == EImportedImageOwnership::BorrowedNative,
                   "Owned native image import is not implemented");

    auto image = VulkanImage::from(
        _render,
        static_cast<VkImage>(desc.nativeHandle),
        toVk(desc.format),
        toVk(desc.usage),
        desc.extent.width,
        desc.extent.height,
        desc.mipLevels,
        desc.arrayLayers,
        desc.initialLayout);
    if (!desc.label.empty()) {
        image->setDebugName(desc.label);
    }
    return image;
}

std::shared_ptr<IImageView> VulkanRenderResourceFactory::createImageView(
    std::shared_ptr<IImage> image,
    const ImageViewCreateInfo& desc)
{
    if (_render == nullptr || _render->getVmaAllocator() == VK_NULL_HANDLE)
    {
        // The backend is gone; creating the view would call into a destroyed device and throw out of
        // teardown. Name the caller instead: something still holding this resource outlived the frame.
        YA_CORE_ERROR("[Vulkan] image view '{}' requested after the device is gone", desc.label);
        YA_CORE_ERROR("{}", StackTrace::capture(2, 20).toString());
        return nullptr;
    }
    auto vkImage = std::dynamic_pointer_cast<VulkanImage>(std::move(image));
    YA_CORE_ASSERT(vkImage, "Cannot create a Vulkan image view from a non-Vulkan image");

    VulkanImageView::CreateInfo createInfo{};
    createInfo.viewType       = toVk(desc.viewType);
    createInfo.aspectFlags    = desc.aspectFlags;
    createInfo.baseMipLevel   = desc.baseMipLevel;
    createInfo.levelCount     = desc.levelCount;
    createInfo.baseArrayLayer = desc.baseArrayLayer;
    createInfo.layerCount     = desc.layerCount;
    if (!desc.components.isIdentity()) {
        createInfo.components = toVk(desc.components);
    }

    auto view = VulkanImageView::create(_render, std::move(vkImage), createInfo);
    if (view && !desc.label.empty()) {
        view->setDebugName(desc.label);
    }
    return view;
}

} // namespace ya
