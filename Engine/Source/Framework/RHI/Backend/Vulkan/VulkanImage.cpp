#include "RHI/Backend/Vulkan/VulkanImage.h"

#include "Core/StackTrace.h"
#include "RHI/Backend/Vulkan/VulkanBuffer.h"
#include "RHI/Backend/Vulkan/VulkanRender.h"
#include "RHI/Backend/Vulkan/VulkanUtils.h"

#include "RHI/Backend/Vulkan/VulkanMemoryAllocator.h"

namespace ya
{

size_t VulkanImage::SubresourceLayoutKeyHash::operator()(const SubresourceLayoutKey& key) const
{
    size_t seed = std::hash<uint32_t>{}(key.aspect);
    seed ^= std::hash<uint32_t>{}(key.mip) + 0x9e3779b9u + (seed << 6u) + (seed >> 2u);
    seed ^= std::hash<uint32_t>{}(key.layer) + 0x9e3779b9u + (seed << 6u) + (seed >> 2u);
    return seed;
}

// Helper function to get the correct aspect mask based on image format
static VkImageAspectFlags getAspectMask(VkFormat format)
{
    switch (format) {
    case VK_FORMAT_D16_UNORM:
    case VK_FORMAT_D32_SFLOAT:
    case VK_FORMAT_X8_D24_UNORM_PACK32:
        return VK_IMAGE_ASPECT_DEPTH_BIT;

    case VK_FORMAT_S8_UINT:
        return VK_IMAGE_ASPECT_STENCIL_BIT;

    case VK_FORMAT_D16_UNORM_S8_UINT:
    case VK_FORMAT_D24_UNORM_S8_UINT:
    case VK_FORMAT_D32_SFLOAT_S8_UINT:
        return VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;


    default:
        // UNREACHABLE();
        return VK_IMAGE_ASPECT_COLOR_BIT;
    }
}

// A combined depth/stencil image cannot be transitioned with only one aspect while
// separateDepthStencilLayouts is off (VUID-VkImageMemoryBarrier-image-03320). The engine
// uses combined layouts throughout, so transitioning both aspects is the valid form even
// when the caller's view names only depth.
static VkImageAspectFlags widenToCombinedDepthStencil(VkFormat format, VkImageAspectFlags aspects)
{
    constexpr VkImageAspectFlags combined = VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
    if (getAspectMask(format) == combined && (aspects & combined) != 0) {
        return aspects | combined;
    }
    return aspects;
}

static bool getAccessMask(VkImageLayout layout, VkAccessFlags& mask, bool isSrc)
{
    switch (layout) {
    case VK_IMAGE_LAYOUT_UNDEFINED:
        mask = 0;
        return true;
    case VK_IMAGE_LAYOUT_PREINITIALIZED:
        mask = VK_ACCESS_HOST_WRITE_BIT;
        return true;
    case VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL:
        mask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        return true;
    case VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL:
        mask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        return true;
    case VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL:
        mask = VK_ACCESS_TRANSFER_READ_BIT;
        return true;
    case VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL:
        mask = VK_ACCESS_TRANSFER_WRITE_BIT;
        return true;
    case VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL:
        mask = VK_ACCESS_SHADER_READ_BIT;
        return true;
    case VK_IMAGE_LAYOUT_PRESENT_SRC_KHR:
        mask = isSrc ? VK_ACCESS_MEMORY_READ_BIT : 0;
        return true;
    default:
        return false;
    }
}

static VkPipelineStageFlags getStageMask(VkImageLayout layout, VkAccessFlags accessMask, bool isSrc)
{
    VkPipelineStageFlags stages = 0;
    if (accessMask & VK_ACCESS_HOST_WRITE_BIT) {
        stages |= VK_PIPELINE_STAGE_HOST_BIT;
    }
    if (accessMask & (VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT)) {
        stages |= VK_PIPELINE_STAGE_TRANSFER_BIT;
    }
    if (accessMask & VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT) {
        stages |= VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    }
    if (accessMask & VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT) {
        stages |= VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    }
    if (accessMask & VK_ACCESS_SHADER_READ_BIT) {
        stages |= VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
    }
    if (layout == VK_IMAGE_LAYOUT_PRESENT_SRC_KHR) {
        stages |= VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT;
    }
    if (stages == 0) {
        return isSrc ? VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT : VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT;
    }
    return stages;
}

namespace
{

template <typename Fn>
void forEachAspectFlag(uint32_t aspectMask, Fn&& fn)
{
    for (uint32_t bit = 1; bit != 0; bit <<= 1) {
        if ((aspectMask & bit) != 0) {
            fn(bit);
        }
    }
}

} // namespace

EImageLayout::T VulkanImage::getCompatibilityLayout(uint32_t aspect, uint32_t mip, uint32_t layer) const
{
    if (const auto it = _compatibilitySubresourceLayouts.find(SubresourceLayoutKey{
            .aspect = aspect,
            .mip    = mip,
            .layer  = layer,
        });
        it != _compatibilitySubresourceLayouts.end()) {
        return EImageLayout::fromVk(it->second);
    }
    return getCompatibilityLayout();
}

bool VulkanImage::isFullSubresourceRange(const ImageSubresourceRange& range) const
{
    return range.aspectMask == getAspectMask(_format) &&
           range.baseMipLevel == 0 &&
           range.levelCount == _ci.mipLevels &&
           range.baseArrayLayer == 0 &&
           range.layerCount == _ci.arrayLayers;
}

void VulkanImage::setCompatibilityLayout(EImageLayout::T layout, const ImageSubresourceRange* range)
{
    const VkImageLayout vkLayout = EImageLayout::toVk(layout);
    if (!range) {
        setCompatibilityLayout(layout);
        return;
    }

    if (isFullSubresourceRange(*range)) {
        setCompatibilityLayout(layout);
        return;
    }

    forEachAspectFlag(range->aspectMask, [&](uint32_t aspect) {
        for (uint32_t mip = range->baseMipLevel; mip < range->baseMipLevel + range->levelCount; ++mip) {
            for (uint32_t layer = range->baseArrayLayer; layer < range->baseArrayLayer + range->layerCount; ++layer) {
                _compatibilitySubresourceLayouts[SubresourceLayoutKey{
                    .aspect = aspect,
                    .mip    = mip,
                    .layer  = layer,
                }] = vkLayout;
            }
        }
    });
}

VulkanImage::~VulkanImage()
{
    if (_render != nullptr)
    {
        _render->untrackLiveImage(this);
    }
    // The device is gone when this still runs: the owner outlived the render backend. Name it and
    // show who is releasing it, because the alternative is an abort inside the loader's
    // vkDestroyImageView with nothing to point at.
    if (bOwned && _handle != VK_NULL_HANDLE && _render != nullptr && _render->getVmaAllocator() == VK_NULL_HANDLE)
    {
        YA_CORE_ERROR("[Vulkan] image '{}' ({}x{}, bytes {}) destroyed after the device",
                      _ci.label, _ci.extent.width, _ci.extent.height, _memoryBytes);
        YA_CORE_ERROR("{}", StackTrace::capture(2, 24).toString());
        // The allocator that owns this image is gone; calling into it would fault. The device is
        // already destroyed, so nothing is left to free here but the bookkeeping.
        if (_memoryBytes != 0) {
            _render->releaseGpuMemory(_memoryClass, _memoryBytes);
            _memoryBytes = 0;
        }
        _handle     = VK_NULL_HANDLE;
        _allocation = VK_NULL_HANDLE;
        return;
    }
    if (bOwned) {
        releaseDeviceHandles();
    }
}

std::string VulkanImage::describeForTeardown() const
{
    return std::format("{} ({}x{}, {} bytes)", _ci.label, _ci.extent.width, _ci.extent.height, _memoryBytes);
}

void VulkanImage::releaseDeviceHandles()
{
    if (_handle == VK_NULL_HANDLE || _allocation == VK_NULL_HANDLE || _render == nullptr) {
        return;
    }
    if (_memoryBytes != 0) {
        _render->releaseGpuMemory(_memoryClass, _memoryBytes);
        _memoryBytes = 0;
    }
    if (_render->getVmaAllocator() != VK_NULL_HANDLE) {
        vmaDestroyImage(_render->getVmaAllocator(), _handle, _allocation);
    }
    _handle     = VK_NULL_HANDLE;
    _allocation = VK_NULL_HANDLE;
}

void VulkanImage::setDebugName(const std::string& name)
{
    _render->setDebugObjectName(VK_OBJECT_TYPE_IMAGE, (void*)_handle, name);
    if (_allocation) {
        vmaSetAllocationName(_render->getVmaAllocator(), _allocation, name.c_str());
    }
}

void VulkanImage::transfer(VkCommandBuffer cmdBuf, VulkanBuffer* srcBuffer, VulkanImage* dstImage)
{

    VkBufferImageCopy copyRegion{
        .bufferOffset      = 0,
        .bufferRowLength   = 0,
        .bufferImageHeight = 0,
        .imageSubresource  = VkImageSubresourceLayers{
             .aspectMask     = VK_IMAGE_ASPECT_COLOR_BIT,
             .mipLevel       = 0,
             .baseArrayLayer = 0,
             .layerCount     = 1,
        },
        .imageOffset = VkOffset3D{0, 0, 0},
        .imageExtent = VkExtent3D{
            .width  = dstImage->getWidth(),
            .height = dstImage->getHeight(),
            .depth  = 1,
        },
    };
    vkCmdCopyBufferToImage(cmdBuf,
                           srcBuffer->getHandleAs<VkBuffer>(),
                           dstImage->getVkImage(),
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                           1,
                           &copyRegion);
}

bool VulkanImage::transitionLayout(VkCommandBuffer cmdBuf, VulkanImage* const image,
                                   VkImageLayout oldLayout, VkImageLayout newLayout,
                                   const VkImageSubresourceRange* subresourceRange)
{
    if (image == VK_NULL_HANDLE) {
        YA_CORE_ERROR("VulkanImage::transitionImageLayout image is null");
        return false;
    }
    if (newLayout == oldLayout) {
        return true;
    }
    VkImageMemoryBarrier imb{
        .sType               = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .pNext               = nullptr,
        .srcAccessMask       = {},
        .dstAccessMask       = {},
        .oldLayout           = oldLayout,
        .newLayout           = newLayout,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image               = image->getVkImage(),
        .subresourceRange    = {
               .aspectMask     = getAspectMask(image->_format),
               .baseMipLevel   = 0,
               .levelCount     = VK_REMAINING_MIP_LEVELS,
               .baseArrayLayer = 0,
               .layerCount     = VK_REMAINING_ARRAY_LAYERS,
        },
    };
    if (subresourceRange) {
        imb.subresourceRange = *subresourceRange;
    }
    imb.subresourceRange.aspectMask =
        widenToCombinedDepthStencil(image->_format, imb.subresourceRange.aspectMask);

    if (!getAccessMask(oldLayout, imb.srcAccessMask, true) || !getAccessMask(newLayout, imb.dstAccessMask, false)) {
        YA_ERROR("Unsupported layout transition: {}->{}", std::to_string(oldLayout), std::to_string(newLayout));
        UNREACHABLE();
        return false;
    }

    VkPipelineStageFlags srcStage  = getStageMask(oldLayout, imb.srcAccessMask, true);
    VkPipelineStageFlags destStage = getStageMask(newLayout, imb.dstAccessMask, false);


    vkCmdPipelineBarrier(cmdBuf,
                         srcStage,
                         destStage,
                         0,
                         0,
                         nullptr,
                         0,
                         nullptr,
                         1,
                         &imb);

    // BUG: this real format changed later  after cmd execution, now it's invalid
    if (subresourceRange) {
        ImageSubresourceRange range{
            .aspectMask     = imb.subresourceRange.aspectMask,
            .baseMipLevel   = subresourceRange->baseMipLevel,
            .levelCount     = subresourceRange->levelCount,
            .baseArrayLayer = subresourceRange->baseArrayLayer,
            .layerCount     = subresourceRange->layerCount,
        };
        image->setCompatibilityLayout(EImageLayout::fromVk(newLayout), &range);
    }
    else {
        image->setCompatibilityLayout(EImageLayout::fromVk(newLayout));
    }

    return true;
}

bool VulkanImage::transitionLayouts(VkCommandBuffer cmdBuf, const std::vector<LayoutTransition>& transitions)
{
    if (transitions.empty()) {
        return true;
    }

    std::vector<VkImageMemoryBarrier> barriers;
    VkPipelineStageFlags              srcStages = 0;
    VkPipelineStageFlags              dstStages = 0;

    for (const auto& transition : transitions) {
        if (!transition.image) {
            continue;
        }
        auto oldLayout = transition.useRange
                             ? transition.image->getCompatibilityLayout(
                                   transition.range.aspectMask & (~transition.range.aspectMask + 1u),
                                   transition.range.baseMipLevel,
                                   transition.range.baseArrayLayer)
                             : transition.image->getCompatibilityLayout();
        auto newLayout = transition.newLayout;
        if (oldLayout == newLayout) {
            continue;
        }

        VkImageMemoryBarrier barrier{
            .sType               = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .pNext               = nullptr,
            .srcAccessMask       = 0,
            .dstAccessMask       = 0,
            .oldLayout           = EImageLayout::toVk(oldLayout),
            .newLayout           = EImageLayout::toVk(newLayout),
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image               = transition.image->getVkImage(),
            .subresourceRange    = {},
        };

        barrier.subresourceRange.aspectMask = getAspectMask(transition.image->getVkFormat());
        if (transition.useRange) {
            barrier.subresourceRange.aspectMask     = transition.range.aspectMask;
            barrier.subresourceRange.baseMipLevel   = transition.range.baseMipLevel;
            barrier.subresourceRange.levelCount     = transition.range.levelCount;
            barrier.subresourceRange.baseArrayLayer = transition.range.baseArrayLayer;
            barrier.subresourceRange.layerCount     = transition.range.layerCount;
        } else {
            // No explicit range: cover the entire image
            barrier.subresourceRange.baseMipLevel   = 0;
            barrier.subresourceRange.levelCount     = VK_REMAINING_MIP_LEVELS;
            barrier.subresourceRange.baseArrayLayer = 0;
            barrier.subresourceRange.layerCount     = VK_REMAINING_ARRAY_LAYERS;
        }
        barrier.subresourceRange.aspectMask =
            widenToCombinedDepthStencil(transition.image->getVkFormat(), barrier.subresourceRange.aspectMask);

        if (!getAccessMask(barrier.oldLayout, barrier.srcAccessMask, true) || !getAccessMask(barrier.newLayout, barrier.dstAccessMask, false)) {
            YA_ERROR("Unsupported layout transition: {}->{}", std::to_string(barrier.oldLayout), std::to_string(barrier.newLayout));
            UNREACHABLE();
            continue;
        }

        srcStages |= getStageMask(barrier.oldLayout, barrier.srcAccessMask, true);
        dstStages |= getStageMask(barrier.newLayout, barrier.dstAccessMask, false);
        barriers.push_back(barrier);
        if (transition.useRange) {
            ImageSubresourceRange range = transition.range;
            range.aspectMask            = barrier.subresourceRange.aspectMask;
            transition.image->setCompatibilityLayout(newLayout, &range);
        }
        else {
            transition.image->setCompatibilityLayout(newLayout);
        }
    }

    if (barriers.empty()) {
        return true;
    }

    if (srcStages == 0) {
        srcStages = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
    }
    if (dstStages == 0) {
        dstStages = VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT;
    }

    vkCmdPipelineBarrier(cmdBuf,
                         srcStages,
                         dstStages,
                         0,
                         0,
                         nullptr,
                         0,
                         nullptr,
                         static_cast<uint32_t>(barriers.size()),
                         barriers.data());

    return true;
}

// Helper function to check if a format is supported by the device
static VkImageCreateFlags toVkImageCreateFlags(EImageCreateFlag::T flags)
{
    VkImageCreateFlags vkFlags = 0;
    if (flags & EImageCreateFlag::CubeCompatible)
        vkFlags |= VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;
    if (flags & EImageCreateFlag::MutableFormat)
        vkFlags |= VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
    // Sparse flags are intentionally not mapped here because they require
    // separate feature / sparse-binding support handling.
    if (flags & EImageCreateFlag::Protected)
        vkFlags |= VK_IMAGE_CREATE_PROTECTED_BIT;
    if (flags & EImageCreateFlag::ExtendedUsage)
        vkFlags |= VK_IMAGE_CREATE_EXTENDED_USAGE_BIT;
    if (flags & EImageCreateFlag::Disjoint)
        vkFlags |= VK_IMAGE_CREATE_DISJOINT_BIT;
    return vkFlags;
}

static bool isFormatSupported(VulkanRender* vkRender, VkFormat format, VkImageTiling tiling, VkImageUsageFlags usage, VkImageCreateFlags flags)
{
    VkPhysicalDevice physicalDevice = vkRender->getPhysicalDevice();

    VkImageFormatProperties2 formatProperties = {};
    formatProperties.sType                    = VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2;

    VkPhysicalDeviceImageFormatInfo2 formatInfo = {};
    formatInfo.sType                            = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2;
    formatInfo.format                           = format;
    formatInfo.type                             = VK_IMAGE_TYPE_2D;
    formatInfo.tiling                           = tiling;
    formatInfo.usage                            = usage;
    formatInfo.flags                            = flags;

    VkResult result = vkGetPhysicalDeviceImageFormatProperties2(physicalDevice, &formatInfo, &formatProperties);
    return result == VK_SUCCESS;
}

bool VulkanImage::allocate()
{
    _format     = toVk(_ci.format);
    _usageFlags = toVk(_ci.usage);
    const VkImageCreateFlags vkFlags = toVkImageCreateFlags(_ci.flags);

    // Check format support: prefer OPTIMAL tiling (better performance and wider support)
    bool bSupportsOptimal = isFormatSupported(_render, _format, VK_IMAGE_TILING_OPTIMAL, _usageFlags, vkFlags);
    bool bSupportsLinear  = false;

    VkImageTiling selectedTiling = VK_IMAGE_TILING_OPTIMAL;

    if (!bSupportsOptimal)
    {
        const bool bNeedsOptimalTiling =
            (_usageFlags & (VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                            VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT |
                            VK_IMAGE_USAGE_STORAGE_BIT |
                            VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT)) != 0;

        // Render targets / storage images should fail fast here instead of
        // silently falling back to LINEAR and then exploding later during view
        // creation or rendering on stricter drivers such as MoltenVK.
        if (!bNeedsOptimalTiling) {
            bSupportsLinear = isFormatSupported(_render, _format, VK_IMAGE_TILING_LINEAR, _usageFlags, vkFlags);
        }
        if (bSupportsLinear)
        {
            selectedTiling = VK_IMAGE_TILING_LINEAR;
            YA_CORE_WARN("VulkanImage::allocate format {} does not support OPTIMAL tiling, using LINEAR", std::to_string(_format));
        }
        else
        {
            YA_CORE_ERROR("VulkanImage::allocate format {} is not supported by the device (optimal={}, linear={}, usage={}, flags={})",
                          std::to_string(_format),
                          bSupportsOptimal,
                          bSupportsLinear,
                          static_cast<uint32_t>(_ci.usage),
                          static_cast<uint32_t>(_ci.flags));
            return false;
        }
    }

    // Offscreen/owned images are consumed by the graphics queue only. Sharing
    // them with the present queue is unnecessary, and on some drivers the
    // extra concurrent-sharing constraint can make otherwise valid image
    // descriptions fail creation during startup.
    constexpr VkSharingMode sharingMode        = VK_SHARING_MODE_EXCLUSIVE;
    constexpr uint32_t      queueFamilyCont    = 0;
    const uint32_t*         queueFamilyIndices = nullptr;


    VkImageCreateInfo imageCreateInfo{
        .sType     = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .pNext     = nullptr,
        .flags     = vkFlags,
        .imageType = VK_IMAGE_TYPE_2D,
        .format    = _format,
        .extent    = {
               .width  = _ci.extent.width,
               .height = _ci.extent.height,
               .depth  = _ci.extent.depth,
        },
        .mipLevels             = _ci.mipLevels,
        .arrayLayers           = _ci.arrayLayers,
        .samples               = toVk(_ci.samples),
        .tiling                = selectedTiling,
        .usage                 = _usageFlags,
        .sharingMode           = sharingMode,
        .queueFamilyIndexCount = queueFamilyCont,
        .pQueueFamilyIndices   = queueFamilyIndices,
        .initialLayout         = VK_IMAGE_LAYOUT_UNDEFINED,
    };

    VmaAllocationCreateInfo allocCI{};
    allocCI.usage = VMA_MEMORY_USAGE_AUTO;

    const VkResult createResult = vmaCreateImage(_render->getVmaAllocator(), &imageCreateInfo, &allocCI, &_handle, &_allocation, nullptr);
    if (createResult != VK_SUCCESS) {
        YA_CORE_ERROR(
            "VulkanImage::allocate failed for '{}' (result={}, format={}, extent={}x{}x{}, mips={}, layers={}, samples={}, usage={}, flags={}, initialLayout={})",
            _ci.label,
            static_cast<int32_t>(createResult),
            std::to_string(_format),
            _ci.extent.width,
            _ci.extent.height,
            _ci.extent.depth,
            _ci.mipLevels,
            _ci.arrayLayers,
            static_cast<uint32_t>(_ci.samples),
            static_cast<uint32_t>(_ci.usage),
            static_cast<uint32_t>(_ci.flags),
            static_cast<uint32_t>(_ci.initialLayout));
        return false;
    }


    _compatibilityLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    _compatibilitySubresourceLayouts.clear();
    // ImageCreateInfo::initialLayout describes the first intended use. The
    // physical Vulkan image is still created in UNDEFINED and transitions are
    // recorded by the command-buffer state tracker at first use.
    bOwned = true;
    if (_render != nullptr)
    {
        _render->trackLiveImage(this);
    }

    VmaAllocationInfo allocationInfo{};
    vmaGetAllocationInfo(_render->getVmaAllocator(), _allocation, &allocationInfo);
    _memoryBytes = allocationInfo.size;
    _memoryClass = resolveGpuMemoryClass(_ci.memoryClass, _ci.usage);
    _render->trackGpuMemory(_memoryClass, _memoryBytes);
    return true;
}

} // namespace ya
