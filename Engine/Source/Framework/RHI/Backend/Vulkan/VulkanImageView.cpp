#include "RHI/Backend/Vulkan/VulkanImageView.h"
#include "RHI/Backend/Vulkan/VulkanImage.h"
#include "RHI/Backend/Vulkan/VulkanRender.h"

#include "Core/StackTrace.h"
namespace ya
{

bool VulkanImageView::init(VulkanRender *render, stdptr<VulkanImage> image, const CreateInfo &ci)
{
    _render      = render;
    _image       = image.get();
    _format      = image->getVkFormat();
    _aspectFlags = ci.aspectFlags;
    _subresourceRange = ImageSubresourceRange{
        .aspectMask     = static_cast<uint32_t>(ci.aspectFlags),
        .baseMipLevel   = ci.baseMipLevel,
        .levelCount     = ci.levelCount,
        .baseArrayLayer = ci.baseArrayLayer,
        .layerCount     = ci.layerCount,
    };
    VkImageViewCreateInfo viewCI{
        .sType      = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .pNext      = nullptr,
        .flags      = 0,
        .image      = image->getVkImage(),
        .viewType   = ci.viewType,
        .format     = _format,
        .components = ci.components,
        .subresourceRange = {
            .aspectMask     = _aspectFlags,
            .baseMipLevel   = ci.baseMipLevel,
            .levelCount     = ci.levelCount,
            .baseArrayLayer = ci.baseArrayLayer,
            .layerCount     = ci.layerCount,
        },
    };

    VkResult ret = vkCreateImageView(_render->getDevice(),
                                     &viewCI,
                                     _render->getAllocator(),
                                     &_handle);
    if (ret != VK_SUCCESS) {
        YA_CORE_ERROR("vkCreateImageView failed: result={}, image={}, viewType={}, format={}, aspect={}, baseMip={}, levels={}, baseLayer={}, layers={}",
                      static_cast<int32_t>(ret),
                      reinterpret_cast<uintptr_t>(viewCI.image),
                      static_cast<int32_t>(viewCI.viewType),
                      static_cast<int32_t>(viewCI.format),
                      viewCI.subresourceRange.aspectMask,
                      viewCI.subresourceRange.baseMipLevel,
                      viewCI.subresourceRange.levelCount,
                      viewCI.subresourceRange.baseArrayLayer,
                      viewCI.subresourceRange.layerCount);
        return false;
    }
    return true;
}

VulkanImageView::~VulkanImageView()
{
    // The underlying image is owned elsewhere; this object only releases the
    // native view handle.
    if (_render == nullptr || _render->getVmaAllocator() == VK_NULL_HANDLE)
    {
        // The backend is already torn down. Calling vkDestroyImageView with that device aborts
        // inside the loader, so name the object and the release path instead of crashing there.
        if (_handle != VK_NULL_HANDLE)
        {
            YA_CORE_ERROR("[Vulkan] image view destroyed after the device");
            YA_CORE_ERROR("{}", StackTrace::capture(2, 24).toString());
        }
        _handle = VK_NULL_HANDLE;
        return;
    }
    VK_DESTROY(ImageView, _render->getDevice(), _handle);
}


void VulkanImageView::setDebugName(const std::string &name)
{
    _render->setDebugObjectName(VK_OBJECT_TYPE_IMAGE_VIEW, (void *)_handle, name);
}


stdptr<VulkanImageView> VulkanImageView::create(VulkanRender *render, stdptr<VulkanImage> image, const CreateInfo &ci)
{
    auto ret = makeShared<VulkanImageView>();
    if (!ret->init(render, image, ci)) {
        return nullptr;
    }
    return ret;
}



} // namespace ya
