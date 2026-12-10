#include "RHI/Backend/Vulkan/VulkanRender.h"

#include "RHI/Backend/Vulkan/VulkanImage.h"
#include "RHI/Backend/Vulkan/VulkanCommandSink.h"
#include "RHI/Backend/Vulkan/VulkanDescriptorSet.h"
#include "RHI/Backend/Vulkan/VulkanSampler.h"
#include "RHI/Backend/Vulkan/VulkanRenderSurfaceContext.h"
#include "RHI/Backend/Vulkan/PipelineCacheStore.h"
#include "RHI/NativeWindow.h"

#include <Core/Base.h>
#include <Core/Profiling/PerfKeys.h>
#include <Core/Profiling/PerfState.h>
#include <Core/Profiling/RenderCounters.h>
#include <Core/Log.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <format>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <vector>

#include "Core/Common/DeferredDeletionQueue.h"
#include "RHI/Backend/Vulkan/VulkanUtils.h"
#include "RHI/Core/GpuMemoryBenchSource.h"


#ifdef _WIN32
    #ifndef NOMINMAX
        #define NOMINMAX
    #endif
    #include <windows.h>
#endif



#define panic(...) YA_CORE_ASSERT(false, __VA_ARGS__);

namespace ya
{

void VulkanRender::releaseTrackedSamplers()
{
    for (auto& weakSampler : _trackedSamplers) {
        if (auto sampler = weakSampler.lock()) {
            sampler->destroyNow();
        }
    }
    _trackedSamplers.clear();
}

namespace
{
struct FormatSupportSummary
{
    VkFormat format             = VK_FORMAT_UNDEFINED;
    bool     optimalSampled     = false;
    bool     optimalTransferDst = false;
    bool     linearSampled      = false;
};

FormatSupportSummary queryFormatSupport(VkPhysicalDevice device, VkFormat format)
{
    FormatSupportSummary summary{.format = format};

    auto query = [&](VkImageTiling tiling, VkImageUsageFlags usage)
    {
        VkPhysicalDeviceImageFormatInfo2 formatInfo{};
        formatInfo.sType  = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2;
        formatInfo.format = format;
        formatInfo.type   = VK_IMAGE_TYPE_2D;
        formatInfo.tiling = tiling;
        formatInfo.usage  = usage;

        VkImageFormatProperties2 formatProps{};
        formatProps.sType = VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2;
        return vkGetPhysicalDeviceImageFormatProperties2(device, &formatInfo, &formatProps) == VK_SUCCESS;
    };

    summary.optimalSampled     = query(VK_IMAGE_TILING_OPTIMAL, VK_IMAGE_USAGE_SAMPLED_BIT);
    summary.optimalTransferDst = query(VK_IMAGE_TILING_OPTIMAL, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    summary.linearSampled      = query(VK_IMAGE_TILING_LINEAR, VK_IMAGE_USAGE_SAMPLED_BIT);
    return summary;
}

void logAstcSupport(VkPhysicalDevice device, const VkPhysicalDeviceProperties& props)
{
    VkPhysicalDeviceFeatures deviceFeatures{};
    vkGetPhysicalDeviceFeatures(device, &deviceFeatures);

    const auto astc4x4 = queryFormatSupport(device, VK_FORMAT_ASTC_4x4_SRGB_BLOCK);
    const auto astc8x8 = queryFormatSupport(device, VK_FORMAT_ASTC_8x8_SRGB_BLOCK);

    YA_CORE_INFO("ASTC support for {}:", props.deviceName);
    YA_CORE_INFO("  feature.textureCompressionASTC_LDR = {}", deviceFeatures.textureCompressionASTC_LDR == VK_TRUE ? "true" : "false");
    YA_CORE_INFO("  {}: optimal(sampled)={}, optimal(sampled+transferDst)={}, linear(sampled)={}",
                 std::to_string(astc4x4.format),
                 astc4x4.optimalSampled,
                 astc4x4.optimalTransferDst,
                 astc4x4.linearSampled);
    YA_CORE_INFO("  {}: optimal(sampled)={}, optimal(sampled+transferDst)={}, linear(sampled)={}",
                 std::to_string(astc8x8.format),
                 astc8x8.optimalSampled,
                 astc8x8.optimalTransferDst,
                 astc8x8.linearSampled);
}
} // namespace

TextureFormatSupportInfo VulkanRender::queryTextureFormatSupport(EFormat::T format) const
{
    const auto summary = queryFormatSupport(m_PhysicalDevice, toVk(format));
    return TextureFormatSupportInfo{
        .sampled            = summary.optimalSampled,
        .sampledTransferDst = summary.optimalTransferDst,
        .linearSampled      = summary.linearSampled,
    };
}

bool VulkanRender::isTextureFormatSupported(EFormat::T format, EImageUsage::T usage) const
{
    const auto support = queryTextureFormatSupport(format);
    if ((usage & static_cast<EImageUsage::T>(EImageUsage::TransferDst)) != 0) {
        return support.sampledTransferDst;
    }
    if ((usage & static_cast<EImageUsage::T>(EImageUsage::Sampled)) != 0) {
        return support.sampled;
    }
    return false;
}

bool VulkanRender::supportsMipGeneration(EFormat::T format) const
{
    VkFormatProperties properties{};
    vkGetPhysicalDeviceFormatProperties(m_PhysicalDevice, toVk(format), &properties);

    constexpr VkFormatFeatureFlags required = VK_FORMAT_FEATURE_BLIT_SRC_BIT |
                                               VK_FORMAT_FEATURE_BLIT_DST_BIT |
                                               VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
    const auto usage = static_cast<EImageUsage::T>(EImageUsage::Sampled |
                                                    EImageUsage::TransferSrc |
                                                    EImageUsage::TransferDst);
    return (properties.optimalTilingFeatures & required) == required &&
           isImageFormatSupported(format, usage);
}

namespace
{
VkImageCreateFlags toVkImageCreateFlagsForSupportQuery(EImageCreateFlag::T flags)
{
    VkImageCreateFlags vkFlags = 0;
    if (flags & EImageCreateFlag::CubeCompatible)
        vkFlags |= VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;
    if (flags & EImageCreateFlag::MutableFormat)
        vkFlags |= VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
    if (flags & EImageCreateFlag::Protected)
        vkFlags |= VK_IMAGE_CREATE_PROTECTED_BIT;
    if (flags & EImageCreateFlag::ExtendedUsage)
        vkFlags |= VK_IMAGE_CREATE_EXTENDED_USAGE_BIT;
    if (flags & EImageCreateFlag::Disjoint)
        vkFlags |= VK_IMAGE_CREATE_DISJOINT_BIT;
    return vkFlags;
}
} // namespace

bool VulkanRender::isImageFormatSupported(EFormat::T format,
                                          EImageUsage::T usage,
                                          EImageCreateFlag::T flags,
                                          ESampleCount::T samples) const
{
    VkPhysicalDeviceImageFormatInfo2 formatInfo{
        .sType  = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2,
        .pNext  = nullptr,
        .format = toVk(format),
        .type   = VK_IMAGE_TYPE_2D,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage  = toVk(usage),
        .flags  = toVkImageCreateFlagsForSupportQuery(flags),
    };

    VkImageFormatProperties2 formatProperties{
        .sType = VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2,
    };

    const VkResult result = vkGetPhysicalDeviceImageFormatProperties2(m_PhysicalDevice, &formatInfo, &formatProperties);
    if (result != VK_SUCCESS) {
        return false;
    }

    return (formatProperties.imageFormatProperties.sampleCounts & toVk(samples)) != 0;
}

VkObjectType toVk(ERenderObject type)
{
    switch (type) {
    case ERenderObject::Image:
        return VK_OBJECT_TYPE_IMAGE;
    case ERenderObject::ImageView:
        return VK_OBJECT_TYPE_IMAGE_VIEW;
    case ERenderObject::DescriptorSet:
        return VK_OBJECT_TYPE_DESCRIPTOR_SET;
    // Add more cases as needed
    default:
        UNREACHABLE();
    }
    return VK_OBJECT_TYPE_MAX_ENUM;
}

/// The `gpu_memory` benchmark section of one device: the source that shapes
/// the report plus its registration, both living exactly as long as the
/// device. Defined here and only here -- `VulkanRender.h` forward-declares the
/// probe, so no consumer of the backend pulls in the benchmark headers.
struct GpuMemoryBenchProbe
{
    GpuMemoryBenchSource               source;
    profiling::BenchSourceRegistration registration;

    explicit GpuMemoryBenchProbe(const VulkanRender& render)
        : source([&render] { return render.getGpuMemoryStats(); }),
          registration(profiling::registerBenchSource("gpu_memory", source))
    {
    }
};

VulkanRender::VulkanRender() = default;

// Destructor needs to be defined in .cpp where VulkanDescriptor is complete
VulkanRender::~VulkanRender()
{
    if (_descriptorHelper) {
        delete _descriptorHelper;
        _descriptorHelper = nullptr;
    }
}

void VulkanRender::destroyInternal()
{
    // Stop reporting before anything is destroyed: the source reads the
    // allocator, and a sample taken while the device is coming apart would
    // publish half-torn-down totals as if they were a measurement.
    _gpuMemoryBenchProbe.reset();

    if (m_LogicalDevice) {
        vkDeviceWaitIdle(m_LogicalDevice);
    }
    else {
        std::this_thread::sleep_for(std::chrono::milliseconds(2000));
    }

    // The cache is saved with the device idle and the cache object still alive:
    // this is the shutdown path every run takes (IRender::destroy), so it is the
    // one reproducible place to write it.
    savePipelineCacheData();

    // Destroy every surface context (each waits its own fences and releases its
    // swapchain + sync) before the device goes away. There is no privileged one
    // to destroy first: the registry is the whole set.
    _surfaces.clear();
    // vkDeviceWaitIdle above retired every frame, so the frame fences are free.
    for (VkFence& fence : _frameFences) {
        if (fence != VK_NULL_HANDLE) {
            vkDestroyFence(m_LogicalDevice, fence, getAllocator());
            fence = VK_NULL_HANDLE;
        }
    }
    _frameFences.clear();
    releaseFrameGpuTimingResources();
    releasePassGpuTimingResources();
    VK_DESTROY(PipelineCache, m_LogicalDevice, _pipelineCache);

    _graphicsCommandPool->cleanup();
    if (_presentCommandPool) {
        _presentCommandPool->cleanup();
    }
    // for (auto &[name, sampler] : _samplers) {
    //     VK_DESTROY_A(Sampler, m_LogicalDevice, sampler, getAllocator());
    // }

    // MARK: destroy device

    // Release host-provided default resources (e.g. the GUI texture
    // library) while the device is still alive: their static destructors
    // would otherwise run after device teardown.
    if (auto* source = getBuiltinTextureSource()) {
        source->shutdown();
    }

    // Force-release every factory-created sampler before the device dies.
    releaseTrackedSamplers();

    // Whatever owner outlived the frame gets its images released here, by name, while the device
    // and the allocator are still alive. Their destructors later find the handles cleared.
    releaseLiveImagesAtTeardown();

    if (_vmaAllocator) {
        // Anything still allocated here is freed by the allocator teardown, so the owner never
        // learns it leaked -- the process just exits a little lighter. Name it instead: the two
        // counts are the judgement a shutdown test can assert, and they say which side (a service
        // that outlived the device, or a resource nobody released) without a memory profiler.
        // A block that is still reserved with nothing allocated in it is VMA's own block cache, not
        // a leak: the allocator frees it either way. Only outstanding allocations mean an owner
        // above is still holding device memory.
        VmaTotalStatistics statistics{};
        vmaCalculateStatistics(_vmaAllocator, &statistics);
        const VmaStatistics& live = statistics.total.statistics;
        if (live.allocationCount > 0) {
            YA_CORE_WARN("Vulkan teardown: {} allocation(s) over {} bytes are still owned when the allocator is destroyed",
                         live.allocationCount, live.blockBytes);
        }
        vmaDestroyAllocator(_vmaAllocator);
        _vmaAllocator = VK_NULL_HANDLE;
    }

    if (m_LogicalDevice) {
        vkDestroyDevice(m_LogicalDevice, nullptr);
    }

    if (m_EnableValidationLayers && bSupportDebugUtils) {
        _debugUtils->destroy();
    }
    // The device created these VkSurfaceKHRs (the contexts only presented
    // through them), so it is what releases them.
    for (StartupSurface& startup : _startupSurfaces) {
        if (startup.surface != VK_NULL_HANDLE && startup.target) {
            startup.target->onDestroyVkSurface(_instance, &startup.surface);
        }
    }
    _startupSurfaces.clear();
    vkDestroyInstance(_instance, getAllocator());
}



void VulkanRender::createInstance()
{
    // Check supported Vulkan API version
    VkResult result = vkEnumerateInstanceVersion(&apiVersion);
    if (result == VK_SUCCESS) {
        uint32_t major = VK_VERSION_MAJOR(apiVersion);
        uint32_t minor = VK_VERSION_MINOR(apiVersion);
        uint32_t patch = VK_VERSION_PATCH(apiVersion);
        YA_CORE_INFO("Supported Vulkan API version:{} {}.{}.{}", apiVersion, major, minor, patch);
    }
    YA_CORE_ASSERT(apiVersion >= VK_API_VERSION_1_0, "Vulkan API version 1.0 or higher is required!");
    if (apiVersion < VK_API_VERSION_1_1) {
        apiVersion = VK_API_VERSION_1_0;
    }
    else if (apiVersion < VK_API_VERSION_1_2) {
        apiVersion = VK_API_VERSION_1_1;
    }
    else if (apiVersion < VK_API_VERSION_1_3) {
        apiVersion = VK_API_VERSION_1_2;
    }
    else {
        apiVersion = VK_API_VERSION_1_3;
    }
    // supportedVersion = VK_API_VERSION_1_2;

    YA_CORE_INFO("Using Vulkan API version: {}.{}.{}", VK_VERSION_MAJOR(apiVersion), VK_VERSION_MINOR(apiVersion), VK_VERSION_PATCH(apiVersion));

    VkApplicationInfo appInfo{
        .sType              = VK_STRUCTURE_TYPE_APPLICATION_INFO,
        .pNext              = nullptr,
        .pApplicationName   = "ya Engine",
        .applicationVersion = VK_MAKE_VERSION(1, 0, 0),
        .pEngineName        = "No Engine",
        .engineVersion      = VK_MAKE_VERSION(1, 0, 0),
        .apiVersion         = apiVersion,
    };

    std::vector<DeviceFeature> requestExtensions = _instanceExtensions;
    std::vector<DeviceFeature> requestLayers     = _instanceLayers;

    const auto& required = onGetRequiredInstanceExtensions.executeIfBound();
    for (const auto& ext : required) {
        requestExtensions.push_back(ext);
    }
    if (m_EnableValidationLayers) {
        requestLayers.insert(requestLayers.end(),
                             _instanceValidationLayers.begin(),
                             _instanceValidationLayers.end());
        requestExtensions.push_back({VK_EXT_DEBUG_UTILS_EXTENSION_NAME, true});
    }

    uint32_t extensionCount = 0;
    vkEnumerateInstanceExtensionProperties(nullptr, &extensionCount, nullptr);
    std::vector<VkExtensionProperties> availableExtensions(extensionCount);
    vkEnumerateInstanceExtensionProperties(nullptr, &extensionCount, availableExtensions.data());


    uint32_t layerCount = 0;
    vkEnumerateInstanceLayerProperties(&layerCount, nullptr);
    std::vector<VkLayerProperties> availableLayers(layerCount);
    vkEnumerateInstanceLayerProperties(&layerCount, availableLayers.data());

    std::vector<const char*> extensionNames;
    std::vector<const char*> layerNames;

    bool bSupported = isFeatureSupported(
        "Vulkan instance",
        availableExtensions,
        availableLayers,
        requestExtensions,
        requestLayers,
        extensionNames,
        layerNames);
    YA_CORE_ASSERT(bSupported, "Required feature not supported!");

    if (std::find_if(extensionNames.begin(),
                     extensionNames.end(),
                     [](auto a)
                     { return std::strcmp(a, VK_EXT_DEBUG_UTILS_EXTENSION_NAME) == 0; }) == extensionNames.end()) {
        YA_CORE_WARN("VK_EXT_DEBUG_UTILS_EXTENSION_NAME is not supported, some features may not work!");
    }
    else {
        this->bSupportDebugUtils = true;
    }

    VkInstanceCreateInfo instanceCI{
        .sType                   = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
        .pNext                   = nullptr,
        .flags                   = 0,
        .pApplicationInfo        = &appInfo,
        .enabledLayerCount       = static_cast<uint32_t>(layerNames.size()),
        .ppEnabledLayerNames     = layerNames.data(),
        .enabledExtensionCount   = static_cast<uint32_t>(extensionNames.size()),
        .ppEnabledExtensionNames = extensionNames.data(),
    };
#ifdef __APPLE__
    instanceCI.flags |= VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR;
#endif
    // This lines did noting
    // if (m_EnableValidationLayers) {
    //     const VkDebugUtilsMessengerCreateInfoEXT &debug_messenger_create_info = getDebugMessengerCreateInfoExt();
    //     instanceCI.pNext = (VkDebugUtilsMessengerCreateInfoEXT *)&debug_messenger_create_info;
    // }


    YA_CORE_INFO("About to call vkCreateInstance...");
    result = vkCreateInstance(&instanceCI, getAllocator(), &_instance);
    YA_CORE_ASSERT(result == VK_SUCCESS, "failed to create instance! Result: {} {}", static_cast<int32_t>(result), result);

    YA_CORE_INFO("Vulkan instance created successfully!");
}

void VulkanRender::findPhysicalDevice()
{
    m_PhysicalDevice     = VK_NULL_HANDLE;
    _graphicsQueueFamily = {};
    _presentQueueFamily  = {};
    _deviceCandidates.clear();

    uint32_t deviceCount = 0;
    VK_CALL(vkEnumeratePhysicalDevices(_instance, &deviceCount, nullptr));
    YA_CORE_ASSERT(deviceCount > 0, "Failed to find GPUs with Vulkan support!");
    std::vector<VkPhysicalDevice> devices(deviceCount);
    VK_CALL(vkEnumeratePhysicalDevices(_instance, &deviceCount, devices.data()));
    YA_CORE_INFO("Found {} physical devices", deviceCount);

    auto getDeviceTypeStr = [](VkPhysicalDeviceType type) -> std::string
    {
        switch (type) {
            CASE_ENUM_TO_STR(VK_PHYSICAL_DEVICE_TYPE_OTHER);
            CASE_ENUM_TO_STR(VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU);
            CASE_ENUM_TO_STR(VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU);
            CASE_ENUM_TO_STR(VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU);
            CASE_ENUM_TO_STR(VK_PHYSICAL_DEVICE_TYPE_CPU);
        default:
            return std::format("Unknown device type: {}", (int)type);
        }
    };

    auto getDeviceScore = [](VkPhysicalDevice device) -> int
    {
        VkPhysicalDeviceProperties deviceProperties;
        vkGetPhysicalDeviceProperties(device, &deviceProperties);

        int score = 0;
        switch (deviceProperties.deviceType) {
        case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU:
            score += 1000;
            break;
        case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU:
            score += 500;
            break;
        case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU:
            score += 100;
            break;
        case VK_PHYSICAL_DEVICE_TYPE_CPU:
            score += 50;
            break;
        default:
            break;
        }

        VkPhysicalDeviceFeatures deviceFeatures;
        vkGetPhysicalDeviceFeatures(device, &deviceFeatures);
        if (deviceFeatures.geometryShader) {
            score += 100;
        }

        return score;
    };

    for (const auto& device : devices) {
        PhysicalDeviceCandidate candidate;

        candidate.device = device;
        vkGetPhysicalDeviceProperties(device, &candidate.properties);

        printf("==========================================\n");
        YA_CORE_INFO("Found device: {} {}", candidate.properties.deviceName, (uintptr_t)device);
        YA_CORE_INFO("Device type: {}", getDeviceTypeStr(candidate.properties.deviceType));
        YA_CORE_INFO("Vendor ID: {}", candidate.properties.vendorID);
        YA_CORE_INFO("Device ID: {}", candidate.properties.deviceID);
        YA_CORE_INFO("API version: {}.{}.{}",
                     VK_VERSION_MAJOR(candidate.properties.apiVersion),
                     VK_VERSION_MINOR(candidate.properties.apiVersion),
                     VK_VERSION_PATCH(candidate.properties.apiVersion));
        logAstcSupport(device, candidate.properties);

        bool bSkip = false;
        for (const auto& disabledCard : _disabledGraphicsCards) {
            if (std::string(candidate.properties.deviceName).find(disabledCard) != std::string::npos) {
                YA_CORE_WARN("Skipping device {} because it matches disabled graphics card '{}'", candidate.properties.deviceName, disabledCard);
                bSkip = true;
                break;
            }
        }
        if (bSkip) {
            continue;
        }


        candidate.score = getDeviceScore(device);

        // Preferred-format bonus is asked of every startup surface: with more
        // than one, no single surface's formats stand in for the others'.
        for (const StartupSurface& startup : _startupSurfaces) {
            uint32_t formatCount = 0;
            VK_CALL(vkGetPhysicalDeviceSurfaceFormatsKHR(device, startup.surface, &formatCount, nullptr));
            if (formatCount == 0) {
                continue;
            }
            std::vector<VkSurfaceFormatKHR> formats(formatCount);
            VK_CALL(vkGetPhysicalDeviceSurfaceFormatsKHR(device, startup.surface, &formatCount, formats.data()));
            for (const auto& format : formats) {
                if (format.format == VK_FORMAT_B8G8R8A8_UNORM && format.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
                    candidate.score += 100;
                    break;
                }
            }
        }

        uint32_t familyCount = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(device, &familyCount, nullptr);
        std::vector<VkQueueFamilyProperties> families(familyCount);
        vkGetPhysicalDeviceQueueFamilyProperties(device, &familyCount, families.data());
        candidate.queueFamilyCount = familyCount;

        YA_CORE_INFO("Device score: {}", candidate.score);
        YA_CORE_INFO("Queue family count: {}", familyCount);

        std::vector<QueueFamilyIndices> graphicsQueueFamilies;
        // Only all-startup-surfaces families: the device enables ONE present
        // family, so a family that cannot present to every surface the device is
        // created for would leave one of them unpresentable at creation time.
        std::vector<QueueFamilyIndices> presentQueueFamilies;

        int32_t familyIndex = 0;
        for (const auto& queueFamily : families) {
            if (queueFamily.queueCount == 0) {
                ++familyIndex;
                continue;
            }

            if (queueFamily.queueFlags & VK_QUEUE_GRAPHICS_BIT) {
                YA_CORE_TRACE("\tGraphics queue family index: {}:{}, queue count: {}", graphicsQueueFamilies.size(), familyIndex, queueFamily.queueCount);
                graphicsQueueFamilies.push_back({
                    .queueFamilyIndex = familyIndex,
                    .queueCount       = (int32_t)queueFamily.queueCount,
                });
            }

            bool bPresentsEveryStartupWindow = hasStartupSurfaces();
            for (const StartupSurface& startup : _startupSurfaces) {
                VkBool32 bSupport = VK_FALSE;
                VK_CALL(vkGetPhysicalDeviceSurfaceSupportKHR(device, familyIndex, startup.surface, &bSupport));
                if (!bSupport) {
                    bPresentsEveryStartupWindow = false;
                    break;
                }
            }
            if (bPresentsEveryStartupWindow) {
                YA_CORE_TRACE("\tPresent queue family index: {}:{}, queue count: {}", presentQueueFamilies.size(), familyIndex, queueFamily.queueCount);
                presentQueueFamilies.push_back({
                    .queueFamilyIndex = familyIndex,
                    .queueCount       = (int32_t)queueFamily.queueCount,
                });
            }

            ++familyIndex;
        }

        printf("==========================================\n");

        // The present family is a requirement because the device was created
        // for windows (`initStartupSurfaces` rejects an empty set); the guard
        // keeps this query honest if that ever changes.
        if (graphicsQueueFamilies.empty() || (hasStartupSurfaces() && presentQueueFamilies.empty())) {
            YA_CORE_WARN("Skipping device {}, missing required queue families", candidate.properties.deviceName);
            continue;
        }


        bool foundSeparate = false;
        for (const auto& graphicsQueueFamily : graphicsQueueFamilies) {
            for (const auto& presentQueueFamily : presentQueueFamilies) {
                if (graphicsQueueFamily.queueFamilyIndex != presentQueueFamily.queueFamilyIndex) {
                    candidate.graphicsQueue = graphicsQueueFamily;
                    candidate.presentQueue  = presentQueueFamily;
                    foundSeparate           = true;
                    break;
                }
            }
            if (foundSeparate) {
                break;
            }
        }

        if (!foundSeparate) {
            candidate.graphicsQueue = graphicsQueueFamilies[0];
            // No present families exist on a device created without a window;
            // reusing the graphics family keeps the queue plan valid and the
            // family is never used to present.
            candidate.presentQueue = presentQueueFamilies.empty() ? graphicsQueueFamilies[0]
                                                                 : presentQueueFamilies[0];
        }

        _deviceCandidates.push_back(candidate);
    }
    std::ranges::sort(_deviceCandidates, [](const PhysicalDeviceCandidate& a, const PhysicalDeviceCandidate& b)
                      { return a.score > b.score; });

    if (_deviceCandidates.empty()) {
        YA_CORE_ERROR("No suitable physical devices found");
        return;
    }

    const auto& selected           = _deviceCandidates.front();
    m_PhysicalDevice               = selected.device;
    _graphicsQueueFamily           = selected.graphicsQueue;
    _presentQueueFamily            = selected.presentQueue;

    YA_CORE_INFO("Selected physical device: {}", (uintptr_t)m_PhysicalDevice);
    YA_CORE_INFO("Graphics queue idx: {} count: {}", _graphicsQueueFamily.queueFamilyIndex, _graphicsQueueFamily.queueCount);
    YA_CORE_INFO("Present queue idx {} count: {}", _presentQueueFamily.queueFamilyIndex, _presentQueueFamily.queueCount);

    vkGetPhysicalDeviceMemoryProperties(m_PhysicalDevice, &_physicalMemoryProperties);
    // YA_CORE_INFO("Memory Type Count: {}", _memoryProperties.memoryTypeCount);
}

void VulkanRender::createStartupSurfaceHandles()
{
    // One VkSurfaceKHR per startup surface, created before device pick: which
    // queue families can present is what the queue plan is chosen from.
    for (StartupSurface& startup : _startupSurfaces) {
        YA_CORE_ASSERT(startup.target != nullptr, "A startup surface requires a presentation surface");
        const bool ok = startup.target->onCreateVkSurface(_instance, &startup.surface);
        YA_CORE_ASSERT(ok && startup.surface != VK_NULL_HANDLE,
                       "Failed to create the VkSurfaceKHR of a startup surface");
    }
}

bool VulkanRender::createLogicDevice(uint32_t graphicsQueueCount, uint32_t presentQueueCount)
{
    if (_deviceCandidates.empty()) {
        findPhysicalDevice();
    }

    if (_deviceCandidates.empty()) {
        YA_CORE_ERROR("No suitable physical devices available for logical device creation");
        return false;
    }

    auto tryCreateForCandidate = [&](const PhysicalDeviceCandidate& candidate) -> VkResult
    {
        m_PhysicalDevice          = candidate.device;
        _physicalDeviceProperties = candidate.properties;
        _graphicsQueueFamily      = candidate.graphicsQueue;
        _presentQueueFamily       = candidate.presentQueue;
        m_LogicalDevice           = VK_NULL_HANDLE;
        _graphicsQueues.clear();
        _presentQueues.clear();
        bOnlyOnePresentQueue = false;

        if ((int)graphicsQueueCount > _graphicsQueueFamily.queueCount) {
            YA_CORE_ERROR("Requested graphics queue count {} exceeds available queue count {} for family index {}",
                          graphicsQueueCount,
                          _graphicsQueueFamily.queueCount,
                          _graphicsQueueFamily.queueFamilyIndex);
            return VK_ERROR_INITIALIZATION_FAILED;
        }

        if ((int)presentQueueCount > _presentQueueFamily.queueCount) {
            YA_CORE_ERROR("Requested present queue count {} exceeds available queue count {} for family index {}",
                          presentQueueCount,
                          _presentQueueFamily.queueCount,
                          _presentQueueFamily.queueFamilyIndex);
            return VK_ERROR_INITIALIZATION_FAILED;
        }


        bool     bSameQueueFamily   = isGraphicsPresentSameQueueFamily();
        uint32_t combinedQueueCount = graphicsQueueCount + presentQueueCount;
        uint32_t queueCreateCount   = graphicsQueueCount;
        if (bSameQueueFamily) {
            if (combinedQueueCount > static_cast<uint32_t>(_graphicsQueueFamily.queueCount)) {
                if (_graphicsQueueFamily.queueCount == 1) {
                    bOnlyOnePresentQueue = true;
                    queueCreateCount     = 1;
                }
                else {
                    YA_CORE_ERROR("Requested combined queue count {} exceeds available queue count {} for family index {}",
                                  combinedQueueCount,
                                  _graphicsQueueFamily.queueCount,
                                  _graphicsQueueFamily.queueFamilyIndex);
                    return VK_ERROR_INITIALIZATION_FAILED;
                }
            }
            else {
                queueCreateCount = combinedQueueCount;
            }
        }
        else {
            if ((int)graphicsQueueCount > _graphicsQueueFamily.queueCount) {
                YA_CORE_ERROR("Requested graphics queue count {} exceeds available queue count {} for family index {}",
                              graphicsQueueCount,
                              _graphicsQueueFamily.queueCount,
                              _graphicsQueueFamily.queueFamilyIndex);
                return VK_ERROR_INITIALIZATION_FAILED;
            }
            if ((int)presentQueueCount > _presentQueueFamily.queueCount) {
                YA_CORE_ERROR("Requested present queue count {} exceeds available queue count {} for family index {}",
                              presentQueueCount,
                              _presentQueueFamily.queueCount,
                              _presentQueueFamily.queueFamilyIndex);
                return VK_ERROR_INITIALIZATION_FAILED;
            }
            queueCreateCount = graphicsQueueCount;
        }


        std::vector<float> graphicsQueuePriorities(queueCreateCount, 0.0f);
        std::vector<float> presentQueuePriorities(presentQueueCount, 1.0f);
        if (bSameQueueFamily && !bOnlyOnePresentQueue) {
            graphicsQueuePriorities.insert(graphicsQueuePriorities.end(),
                                           presentQueuePriorities.begin(),
                                           presentQueuePriorities.end());
        }

        std::vector<VkDeviceQueueCreateInfo> deviceQueueCIs;
        deviceQueueCIs.push_back({
            .sType            = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
            .pNext            = nullptr,
            .flags            = 0,
            .queueFamilyIndex = static_cast<uint32_t>(_graphicsQueueFamily.queueFamilyIndex),
            .queueCount       = queueCreateCount,
            .pQueuePriorities = graphicsQueuePriorities.data(),
        });
        if (!bSameQueueFamily) {
            deviceQueueCIs.push_back({
                .sType            = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
                .pNext            = nullptr,
                .flags            = 0,
                .queueFamilyIndex = static_cast<uint32_t>(_presentQueueFamily.queueFamilyIndex),
                .queueCount       = presentQueueCount,
                .pQueuePriorities = presentQueuePriorities.data(),
            });
        }

        auto requestExtensions = _deviceExtensions;
        auto requestLayers     = _deviceLayers;

        uint32_t extensionCount = 0;
        VK_CALL(vkEnumerateDeviceExtensionProperties(m_PhysicalDevice, nullptr, &extensionCount, nullptr));
        std::vector<VkExtensionProperties> availableExtensions(extensionCount);
        VK_CALL(vkEnumerateDeviceExtensionProperties(m_PhysicalDevice, nullptr, &extensionCount, availableExtensions.data()));

#ifdef __APPLE__
        constexpr const char* PORTABILITY_SUBSET_EXTENSION_NAME = "VK_KHR_portability_subset";
        const bool bHasPortabilitySubset = std::any_of(
            availableExtensions.begin(),
            availableExtensions.end(),
            [](const VkExtensionProperties& ext)
            { return std::strcmp(ext.extensionName, PORTABILITY_SUBSET_EXTENSION_NAME) == 0; });
        if (bHasPortabilitySubset) {
            requestExtensions.push_back({PORTABILITY_SUBSET_EXTENSION_NAME, true});
        }
#endif

        uint32_t layerCount = 0;
        VK_CALL(vkEnumerateDeviceLayerProperties(m_PhysicalDevice, &layerCount, nullptr));
        std::vector<VkLayerProperties> availableLayers(layerCount);
        VK_CALL(vkEnumerateDeviceLayerProperties(m_PhysicalDevice, &layerCount, availableLayers.data()));

        std::vector<const char*> extensionNames;
        std::vector<const char*> layerNames;

        bool bSupported = isFeatureSupported(
            "Vulkan device",
            availableExtensions,
            availableLayers,
            requestExtensions,
            requestLayers,
            extensionNames,
            layerNames);
        if (!bSupported) {
            YA_CORE_ERROR("Vulkan device is not suitable for {}", candidate.properties.deviceName);
            return VK_ERROR_FEATURE_NOT_PRESENT;
        }

        VkPhysicalDeviceFeatures supportedFeatures{};
        vkGetPhysicalDeviceFeatures(m_PhysicalDevice, &supportedFeatures);

        VkPhysicalDeviceFeatures physicalDeviceFeatures = {};
        physicalDeviceFeatures.samplerAnisotropy         = supportedFeatures.samplerAnisotropy;
        physicalDeviceFeatures.fillModeNonSolid          = supportedFeatures.fillModeNonSolid;
        physicalDeviceFeatures.geometryShader            = supportedFeatures.geometryShader;
        physicalDeviceFeatures.multiDrawIndirect         = supportedFeatures.multiDrawIndirect;
        physicalDeviceFeatures.drawIndirectFirstInstance = supportedFeatures.drawIndirectFirstInstance;
        bSupportsGeometryShader                         = supportedFeatures.geometryShader;
        if (!bSupportsGeometryShader) {
            YA_CORE_WARN("geometryShader is not supported on {}; geometry shader pipelines must be disabled or use fallback shaders", candidate.properties.deviceName);
        }

        const bool bHasExtendedDynamicState3 = std::find_if(extensionNames.begin(),
                                                            extensionNames.end(),
                                                            [](const char* name)
                                                            { return std::strcmp(name, VK_EXT_EXTENDED_DYNAMIC_STATE_3_EXTENSION_NAME) == 0; }) != extensionNames.end();
        const bool bHasExtendedDynamicState = std::find_if(extensionNames.begin(),
                                                           extensionNames.end(),
                                                           [](const char* name)
                                                           { return std::strcmp(name, VK_EXT_EXTENDED_DYNAMIC_STATE_EXTENSION_NAME) == 0; }) != extensionNames.end();
#ifdef VK_EXT_MESH_SHADER_EXTENSION_NAME
        const bool bHasMeshShaderExtension = std::find_if(extensionNames.begin(),
                                                          extensionNames.end(),
                                                          [](const char* name)
                                                          { return std::strcmp(name, VK_EXT_MESH_SHADER_EXTENSION_NAME) == 0; }) != extensionNames.end();
#else
        const bool bHasMeshShaderExtension = false;
#endif

        VkPhysicalDeviceExtendedDynamicState3FeaturesEXT supportedExtendedDynamicState3Features{};
        supportedExtendedDynamicState3Features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTENDED_DYNAMIC_STATE_3_FEATURES_EXT;

        VkPhysicalDeviceExtendedDynamicStateFeaturesEXT supportedExtendedDynamicStateFeatures{};
        supportedExtendedDynamicStateFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTENDED_DYNAMIC_STATE_FEATURES_EXT;
        supportedExtendedDynamicStateFeatures.pNext = bHasExtendedDynamicState3 ? &supportedExtendedDynamicState3Features : nullptr;

        VkPhysicalDeviceDynamicRenderingFeatures supportedDynamicRenderingFeatures{};
        supportedDynamicRenderingFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES;
        supportedDynamicRenderingFeatures.pNext = &supportedExtendedDynamicStateFeatures;

        VkPhysicalDeviceVulkan12Features supportedVulkan12Features{};
        supportedVulkan12Features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
        supportedVulkan12Features.pNext = &supportedDynamicRenderingFeatures;

        VkPhysicalDeviceVulkan11Features supportedVulkan11Features{};
        supportedVulkan11Features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES;
        supportedVulkan11Features.pNext = &supportedVulkan12Features;

#ifdef VK_EXT_MESH_SHADER_EXTENSION_NAME
        VkPhysicalDeviceMeshShaderFeaturesEXT supportedMeshShaderFeatures{};
        supportedMeshShaderFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MESH_SHADER_FEATURES_EXT;
        supportedMeshShaderFeatures.pNext = &supportedVulkan11Features;
#endif

        VkPhysicalDeviceFeatures2 features2{};
        features2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
#ifdef VK_EXT_MESH_SHADER_EXTENSION_NAME
        features2.pNext = bHasMeshShaderExtension ? static_cast<void*>(&supportedMeshShaderFeatures) : static_cast<void*>(&supportedVulkan11Features);
#else
        features2.pNext = &supportedVulkan11Features;
#endif
        vkGetPhysicalDeviceFeatures2(m_PhysicalDevice, &features2);
        if (!supportedDynamicRenderingFeatures.dynamicRendering) {
            YA_CORE_ERROR("Dynamic rendering is not supported on {}", candidate.properties.deviceName);
            return VK_ERROR_FEATURE_NOT_PRESENT;
        }

        VkPhysicalDeviceVulkan11Features vulkan11Features{
            .sType                = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES,
            .pNext                = nullptr,
            .shaderDrawParameters = supportedVulkan11Features.shaderDrawParameters,
        };

        // `YA_VULKAN_NO_NON_UNIFORM=1` forces the literal-switch encoding on a
        // device that supports the native one. It is the control for proving the
        // two encodings produce the same image on one backend; it changes no
        // device fact, only which table profile is selected.
        const bool bDisableNonUniform =
            std::getenv("YA_VULKAN_NO_NON_UNIFORM") != nullptr;
        VkPhysicalDeviceVulkan12Features vulkan12Features{
            .sType             = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES,
            .pNext             = &vulkan11Features,
            .drawIndirectCount = supportedVulkan12Features.drawIndirectCount,
            // The indexed-texture table samples a sampler array at a dynamic
            // index; without this feature the profile falls back to the
            // generated constant switch.
            .shaderSampledImageArrayNonUniformIndexing =
                (supportedVulkan12Features.shaderSampledImageArrayNonUniformIndexing == VK_TRUE && !bDisableNonUniform)
                    ? VK_TRUE
                    : VK_FALSE,
        };

        VkPhysicalDeviceDynamicRenderingFeatures dynamicRenderingFeatures{
            .sType            = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES,
            .pNext            = &vulkan12Features,
            .dynamicRendering = VK_TRUE,
        };

        VkPhysicalDeviceExtendedDynamicStateFeaturesEXT extendedDynamicStateFeatures{
            .sType               = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTENDED_DYNAMIC_STATE_FEATURES_EXT,
            .pNext               = &dynamicRenderingFeatures,
            .extendedDynamicState = bHasExtendedDynamicState ? VK_TRUE : VK_FALSE,
        };

        VkPhysicalDeviceExtendedDynamicState3FeaturesEXT extendedDynamicState3Features{
            .sType                            = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTENDED_DYNAMIC_STATE_3_FEATURES_EXT,
            .pNext                            = &extendedDynamicStateFeatures,
            .extendedDynamicState3PolygonMode = bHasExtendedDynamicState3 && supportedExtendedDynamicState3Features.extendedDynamicState3PolygonMode,
        };
        void* deviceFeaturesNext = extendedDynamicState3Features.extendedDynamicState3PolygonMode ? static_cast<void*>(&extendedDynamicState3Features) : static_cast<void*>(&extendedDynamicStateFeatures);

#ifdef VK_EXT_MESH_SHADER_EXTENSION_NAME
        VkPhysicalDeviceMeshShaderFeaturesEXT meshShaderFeatures{
            .sType      = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MESH_SHADER_FEATURES_EXT,
            .pNext      = deviceFeaturesNext,
            .taskShader = bHasMeshShaderExtension && supportedMeshShaderFeatures.taskShader,
            .meshShader = bHasMeshShaderExtension && supportedMeshShaderFeatures.meshShader,
        };
        if (meshShaderFeatures.meshShader) {
            deviceFeaturesNext = &meshShaderFeatures;
        }
#endif

        VkDeviceCreateInfo deviceCreateInfo = {
            .sType                   = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
            .pNext                   = deviceFeaturesNext,
            .flags                   = 0,
            .queueCreateInfoCount    = static_cast<uint32_t>(deviceQueueCIs.size()),
            .pQueueCreateInfos       = deviceQueueCIs.data(),
            .enabledLayerCount       = static_cast<uint32_t>(layerNames.size()),
            .ppEnabledLayerNames     = layerNames.data(),
            .enabledExtensionCount   = static_cast<uint32_t>(extensionNames.size()),
            .ppEnabledExtensionNames = extensionNames.data(),
            .pEnabledFeatures        = &physicalDeviceFeatures,

        };

        VkResult ret = vkCreateDevice(m_PhysicalDevice,
                                      &deviceCreateInfo,
                                      nullptr,
                                      &m_LogicalDevice);
        VK_CALL(ret);
        if (ret != VK_SUCCESS) {
            return ret;
        }

        uint32_t queueFamilyCount = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(m_PhysicalDevice, &queueFamilyCount, nullptr);
        std::vector<VkQueueFamilyProperties> queueFamilies(queueFamilyCount);
        vkGetPhysicalDeviceQueueFamilyProperties(m_PhysicalDevice, &queueFamilyCount, queueFamilies.data());
        const bool bHasComputeQueue = std::any_of(queueFamilies.begin(), queueFamilies.end(), [](const VkQueueFamilyProperties& family) {
            return family.queueCount > 0 && (family.queueFlags & VK_QUEUE_COMPUTE_BIT) != 0;
        });

        _capabilities.geometryShader           = bSupportsGeometryShader;
        _capabilities.computeShader            = bHasComputeQueue;
        _capabilities.storageBuffer            = true;
        // vkCmdPushConstants and the push-constant range in a pipeline layout are
        // Vulkan 1.0 core, so every device this backend can create has the stage.
        _capabilities.pushConstant             = true;
        _capabilities.drawIndirect             = true;
        _capabilities.drawIndexedIndirect      = true;
        // vertexOffset in vkCmdDrawIndexed is Vulkan 1.0 core, so every device
        // this backend can create supports it -- a device fact, not a default.
        _capabilities.baseVertexDraw           = true;
        _capabilities.drawIndexedIndirectCount = supportedVulkan12Features.drawIndirectCount &&
                                                 supportedFeatures.multiDrawIndirect &&
                                                 supportedFeatures.drawIndirectFirstInstance;
        // The indexed-texture budget, stated from the device limits. Vulkan
        // maxDescriptorSet* is pipeline-wide, so the table's capacity is one of
        // several consumers of the same number.
        {
            const auto& limits = _physicalDeviceProperties.limits;
            _capabilities.indexedTextures = {
                .nonUniformSupported   = supportedVulkan12Features.shaderSampledImageArrayNonUniformIndexing == VK_TRUE,
                .nonUniformEnabled     = vulkan12Features.shaderSampledImageArrayNonUniformIndexing == VK_TRUE,
                .maxStageSamplers      = limits.maxPerStageDescriptorSamplers,
                .maxStageSampledImages = limits.maxPerStageDescriptorSampledImages,
                .maxStageResources     = limits.maxPerStageResources,
                .maxSetSamplers        = limits.maxDescriptorSetSamplers,
                .maxSetSampledImages   = limits.maxDescriptorSetSampledImages,
                // Vulkan has no GL combined-unit ceiling; the pipeline-wide
                // descriptor-set limits above apply.
                .maxCombinedSamplers   = limits.maxDescriptorSetSamplers,
            };
            const auto indexedProfile = _capabilities.indexedTextures.select();
            YA_CORE_INFO("Indexed textures: supported={} enabled={} stageSamplers={} stageImages={} profile={}",
                         _capabilities.indexedTextures.nonUniformSupported,
                         _capabilities.indexedTextures.nonUniformEnabled,
                         _capabilities.indexedTextures.maxStageSamplers,
                         _capabilities.indexedTextures.maxStageSampledImages,
                         indexedProfile ? indexed_texture::info(*indexedProfile).name : "unavailable");
        }
        _capabilities.dynamicRendering         = dynamicRenderingFeatures.dynamicRendering == VK_TRUE;
        bSupportsExtendedDynamicState          = (candidate.properties.apiVersion >= VK_API_VERSION_1_3) ||
                                                 (bHasExtendedDynamicState && supportedExtendedDynamicStateFeatures.extendedDynamicState == VK_TRUE);
        _capabilities.dynamicCullMode          = bSupportsExtendedDynamicState;
        if (!bSupportsExtendedDynamicState) {
            YA_CORE_WARN("CULL_MODE dynamic state is unavailable on {}; pipelines must bake cull mode statically", candidate.properties.deviceName);
        }
#ifdef __APPLE__
        _capabilities.portabilitySubset   = bHasPortabilitySubset;
#endif
#ifdef VK_EXT_MESH_SHADER_EXTENSION_NAME
        _capabilities.taskShader          = meshShaderFeatures.taskShader == VK_TRUE;
        _capabilities.meshShader          = meshShaderFeatures.meshShader == VK_TRUE;
#endif
        // The one mip reduction this backend implements is a linear blit chain. Claiming it here and
        // refusing anything else in the sink keeps a single truth; the check below warns if the
        // reference colour format cannot actually be blitted, so "claims support but cannot" surfaces
        // at boot instead of as a wrong image.
        _capabilities.mipGenerationModes = mipGenerationModeBit(EMipGenerationMode::LinearBlit);
        if (!supportsMipGeneration(EFormat::R8G8B8A8_UNORM, EMipGenerationMode::LinearBlit)) {
            YA_CORE_WARN("Vulkan: capabilities claim LinearBlit mip generation but R8G8B8A8_UNORM reports it unsupported");
        }

        for (uint32_t i = 0; i < graphicsQueueCount; i++) {
            VkQueue queue = VK_NULL_HANDLE;
            vkGetDeviceQueue(m_LogicalDevice, _graphicsQueueFamily.queueFamilyIndex, i, &queue);
            if (queue == VK_NULL_HANDLE) {
                YA_CORE_ERROR("Failed to get graphics queue!");
                vkDestroyDevice(m_LogicalDevice, nullptr);
                m_LogicalDevice = VK_NULL_HANDLE;
                return VK_ERROR_INITIALIZATION_FAILED;
            }

            _graphicsQueues.emplace_back(_graphicsQueueFamily.queueFamilyIndex, i, queue, false);
            setDebugObjectName(VK_OBJECT_TYPE_QUEUE,
                               queue,
                               std::format("GraphicsQueue_{}", i).c_str());
        }
        for (uint32_t i = 0; i < presentQueueCount; i++) {
            VkQueue queue = VK_NULL_HANDLE;
            vkGetDeviceQueue(m_LogicalDevice, _presentQueueFamily.queueFamilyIndex, i, &queue);
            if (queue == VK_NULL_HANDLE) {
                YA_CORE_ERROR("Failed to get present queue!");
                vkDestroyDevice(m_LogicalDevice, nullptr);
                m_LogicalDevice = VK_NULL_HANDLE;
                return VK_ERROR_INITIALIZATION_FAILED;
            }
            _presentQueues.emplace_back(_presentQueueFamily.queueFamilyIndex, i, queue, true);
            setDebugObjectName(VK_OBJECT_TYPE_QUEUE,
                               queue,
                               std::format("PresentQueue_{}", i).c_str());
        }

        vkGetPhysicalDeviceMemoryProperties(m_PhysicalDevice, &_physicalMemoryProperties);
        return VK_SUCCESS;
    };

    for (const auto& candidate : _deviceCandidates) {
        YA_CORE_INFO("Trying device: {}", candidate.properties.deviceName);
        VkResult ret = tryCreateForCandidate(candidate);
        if (ret == VK_SUCCESS) {
            captureSelectedDeviceInfo();
            // Initialize VMA after device creation
            VmaAllocatorCreateInfo vmaCI{};
            vmaCI.instance         = _instance;
            vmaCI.physicalDevice   = m_PhysicalDevice;
            vmaCI.device           = m_LogicalDevice;
            vmaCI.vulkanApiVersion = apiVersion;
            VK_CALL(vmaCreateAllocator(&vmaCI, &_vmaAllocator));
            return true;
        }
        YA_CORE_WARN("Failed to create logical device for {}: {}",
                     candidate.properties.deviceName,
                     ret);
    }

    return false;
}

bool VulkanRender::createCommandPool()

{
    _graphicsCommandPool = std::make_unique<VulkanCommandPool>(
        this,
        &getGraphicsQueues()[0],
        VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT);

    // _presentCommandPool  = std::move(VulkanCommandPool(this, _presentQueueFamily.queueFamilyIndex, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT));

    return _graphicsCommandPool->_handle != VK_NULL_HANDLE;
}

void VulkanRender::createPipelineCache()
{
    // Warm start: hand the driver the blob it wrote on a previous run of this GPU,
    // driver version and pipeline shape. A cache is an accelerator, so every failure
    // below ends with an empty cache and a named warning -- never with a failed
    // startup. No shape means no persistence: the driver's key cannot tell two
    // shapes apart, so guessing a namespace is exactly how a pipeline built for a
    // static layout gets reused for a dynamic one.
    std::vector<uint8_t> initial;
    if (_ci.pipelineShapeFingerprint == 0) {
        YA_CORE_WARN("pipeline cache: no pipeline shape fingerprint, keeping the cache in memory only");
    }
    else if (_physicalDeviceProperties.pipelineCacheUUID[0] != 0) {
        const std::span<const uint8_t> uuid(_physicalDeviceProperties.pipelineCacheUUID, VK_UUID_SIZE);
        const std::string              shape = std::format("{:016x}", _ci.pipelineShapeFingerprint);
        _pipelineCachePath = rhi::pipeline_cache::cacheDirectory() / rhi::pipeline_cache::blobFileName(uuid, shape);
        initial            = rhi::pipeline_cache::readBlob(_pipelineCachePath.parent_path(),
                                                           _pipelineCachePath.filename().string());
        if (initial.empty()) {
            YA_CORE_INFO("pipeline cache: cold start for shape {}, will write '{}'", shape, _pipelineCachePath.string());
        }
        else {
            YA_CORE_INFO("pipeline cache: warm start for shape {} with {} bytes from '{}'", shape, initial.size(),
                         _pipelineCachePath.string());
        }
    }

    VkPipelineCacheCreateInfo ci{
        .sType           = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO,
        .pNext           = nullptr,
        .flags           = 0,
        .initialDataSize = initial.size(),
        .pInitialData    = initial.empty() ? nullptr : initial.data(),
    };

    _pipelineCache   = VK_NULL_HANDLE;
    VkResult created = vkCreatePipelineCache(getDevice(), &ci, nullptr, &_pipelineCache);
    if (created != VK_SUCCESS && !initial.empty()) {
        YA_CORE_WARN("pipeline cache: the driver rejected the {} byte blob from '{}' (VkResult {}); starting cold",
                     initial.size(), _pipelineCachePath.string(), created);
        initial.clear();
        ci.initialDataSize = 0;
        ci.pInitialData    = nullptr;
        created            = vkCreatePipelineCache(getDevice(), &ci, nullptr, &_pipelineCache);
    }
    if (created != VK_SUCCESS) {
        _pipelineCache = VK_NULL_HANDLE;
        YA_CORE_WARN("pipeline cache: vkCreatePipelineCache failed (VkResult {}); pipelines are created without a cache",
                     created);
    }

    // Initialize descriptor helper (using new since we use raw pointer)
    _descriptorHelper = new VulkanDescriptorHelper(this);
}

void VulkanRender::savePipelineCacheData()
{
    if (_pipelineCache == VK_NULL_HANDLE || _pipelineCachePath.empty()) {
        return;
    }
    const std::vector<uint8_t> data = rhi::pipeline_cache::collectData(
        [this](size_t& size, void* bytes) {
            return vkGetPipelineCacheData(getDevice(), _pipelineCache, &size, bytes) == VK_SUCCESS;
        });
    if (data.empty()) {
        return;
    }
    if (rhi::pipeline_cache::writeBlob(_pipelineCachePath.parent_path(), _pipelineCachePath.filename().string(), data)) {
        YA_CORE_INFO("pipeline cache: saved {} bytes to '{}'", data.size(), _pipelineCachePath.string());
    }
    else {
        YA_CORE_WARN("pipeline cache: could not write '{}' ({} bytes); the next launch starts cold",
                     _pipelineCachePath.string(), data.size());
    }
}

IDescriptorSetHelper* VulkanRender::getDescriptorHelper()
{
    return _descriptorHelper;
}

void VulkanRender::initExtensionFunctions()
{
#define ASSIGN_VK_FUNCTION(v, func)                              \
    v = (PFN_##func)vkGetDeviceProcAddr(m_LogicalDevice, #func); \
    if (nullptr == (v)) {                                        \
        YA_CORE_WARN(#func "not available");                     \
    }                                                            \
    else {                                                       \
        YA_CORE_INFO(#func "loaded successfully");               \
    }

    // Load VK_EXT_extended_dynamic_state3 extension function pointer
    ASSIGN_VK_FUNCTION(VulkanCommandSink::s_vkCmdSetPolygonModeEXT, vkCmdSetPolygonModeEXT);
    ASSIGN_VK_FUNCTION(VulkanCommandSink::s_vkCmdBeginDebugUtilsLabelEXT, vkCmdBeginDebugUtilsLabelEXT);
    ASSIGN_VK_FUNCTION(VulkanCommandSink::s_vkCmdEndDebugUtilsLabelEXT, vkCmdEndDebugUtilsLabelEXT);
    ASSIGN_VK_FUNCTION(_pfnCmdResetQueryPool, vkCmdResetQueryPool);
    ASSIGN_VK_FUNCTION(_pfnQueueBeginDebugUtilsLabelEXT, vkQueueBeginDebugUtilsLabelEXT);
    ASSIGN_VK_FUNCTION(_pfnQueueEndDebugUtilsLabelEXT, vkQueueEndDebugUtilsLabelEXT);
    // TODO: low vulkan sdk?
    VulkanCommandSink::s_vkCmdBeginRenderingKHR = vkCmdBeginRendering;
    VulkanCommandSink::s_vkCmdEndRenderingKHR   = vkCmdEndRendering;
}

void VulkanRender::allocateCommandBuffers(uint32_t size, std::vector<VkCommandBuffer>& outCommandBuffers)
{
    outCommandBuffers.resize(size, VK_NULL_HANDLE);
    for (uint32_t i = 0; i < size; ++i) {
        bool ok = _graphicsCommandPool->allocateCommandBuffer(VK_COMMAND_BUFFER_LEVEL_PRIMARY, outCommandBuffers[i]);
        if (!ok) {
            YA_CORE_ERROR("Failed to allocate command buffer for index {}", i);
            return;
        }

        setDebugObjectName(VK_OBJECT_TYPE_COMMAND_BUFFER,
                           outCommandBuffers[i],
                           std::format("PrimaryCommandBuffer_{}", i));
        setDebugObjectSummary(VK_OBJECT_TYPE_COMMAND_BUFFER,
                              outCommandBuffers[i],
                              std::format("graphics primary command buffer index={} pool=graphics", i));
    }
}

// IRender interface implementation
void VulkanRender::allocateCommandBuffers(uint32_t count, std::vector<std::shared_ptr<CommandBuffer>>& outBuffers)
{
    std::vector<VkCommandBuffer> vkCommandBuffers;
    allocateCommandBuffers(count, vkCommandBuffers);

    outBuffers.clear();
    outBuffers.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        outBuffers.push_back(std::make_shared<CommandBuffer>(
            std::make_unique<VulkanCommandSink>(this, vkCommandBuffers[i])));
    }
}

bool VulkanRender::isFeatureSupported(
    std::string_view                          contextStr,
    const std::vector<VkExtensionProperties>& availableExtensions,
    const std::vector<VkLayerProperties>&     availableLayers,
    const std::vector<DeviceFeature>&         requestExtensions,
    const std::vector<DeviceFeature>&         requestLayers,
    std::vector<const char*>&                 outExtensionNames,
    std::vector<const char*>&                 outLayerNames,
    bool                                      bDebug)
{

    if (bDebug) {
        YA_CORE_INFO("=================================");
        YA_CORE_INFO("Available {} layers:", contextStr);
        std::string line = "\n";
        for (size_t i = 0; i < availableLayers.size(); i += 3) {
            for (size_t j = i; j < std::min(i + 3, availableLayers.size()); ++j) {
                line += std::format("{:<35}", availableLayers[j].layerName);
            }
            line.push_back('\n');
        }
        YA_CORE_INFO("{}", line);
        YA_CORE_INFO("Available {} extensions:", contextStr);
        line = "\n";
        for (size_t i = 0; i < availableExtensions.size(); i += 3) {
            for (size_t j = i; j < std::min(i + 3, availableExtensions.size()); ++j) {
                line += std::format("{:<35}|", availableExtensions[j].extensionName);
            }
            line.push_back('\n');
        }
        YA_CORE_INFO("{}", line);
    }


    // Clear the output vectors first
    outExtensionNames.clear();
    outLayerNames.clear();

    for (const auto& feat : requestExtensions) {
        if (std::find(outExtensionNames.begin(), outExtensionNames.end(), feat.name.c_str()) != outExtensionNames.end()) {
            continue;
        }
        if (!std::any_of(availableExtensions.begin(),
                         availableExtensions.end(),
                         [&feat](const VkExtensionProperties& ext)
                         {
                             return std::strcmp(ext.extensionName, feat.name.c_str()) == 0;
                         })) {
            YA_CORE_WARN("Extension {} is not supported by the {}", feat.name, contextStr);
            if (feat.bRequired) {
                return false; // If it's a required extension, return false
            }
            continue;
        }
        outExtensionNames.push_back(feat.name.c_str());
    }

    for (const auto& feat : requestLayers) {
        if (std::find(outExtensionNames.begin(), outExtensionNames.end(), feat.name.c_str()) != outExtensionNames.end()) {
            continue;
        }
        if (!std::any_of(
                availableLayers.begin(),
                availableLayers.end(),
                [&feat](const VkLayerProperties& layer)
                {
                    return std::string(layer.layerName) == feat.name;
                })) {

            YA_CORE_WARN("Layer {} is not supported by the {}", feat.name, contextStr);
            if (feat.bRequired) {
                return false; // If it's a required layer, return false
            }
            continue;
        }
        // Debug log to ensure we're adding the correct layer name
        outLayerNames.push_back(feat.name.c_str());
    }

    YA_CORE_INFO("=================================");
    YA_CORE_INFO("Final Extension Names({}):", outExtensionNames.size());
    for (size_t i = 0; i < outExtensionNames.size(); ++i) {
        YA_CORE_INFO("  Final Extension[{}]: {}", i, outExtensionNames[i]);
    }
    YA_CORE_INFO("Final Layer Names({}):", outLayerNames.size());
    for (size_t i = 0; i < outLayerNames.size(); ++i) {
        YA_CORE_INFO("  Final Layer[{}]: {}", i, outLayerNames[i]);
    }


    return true;
}

bool VulkanRender::createStartupSurfaces()
{
    // The device holds every startup surface's swapchain + sync from here on.
    for (const StartupSurface& startup : _startupSurfaces) {
        auto context = std::make_unique<VulkanRenderSurfaceContext>();
        if (!context->adoptStartupSurface(this, *startup.target, startup.surface, startup.swapchainCI)) {
            return false;
        }
        registerSurface(std::move(context));
    }
    return true;
}

SurfaceId VulkanRender::registerSurface(std::unique_ptr<VulkanRenderSurfaceContext> context)
{
    if (!context) {
        return {};
    }

    // Reuse a freed slot when there is one, so opening and closing windows does
    // not grow the registry without bound. The generation is what keeps an id
    // that outlived its surface from resolving to the new tenant.
    for (uint32_t index = 0; index < _surfaces.size(); ++index) {
        if (_surfaces[index].generation == 0) {
            _surfaces[index].generation = _nextSurfaceGeneration++;
            _surfaces[index].context    = std::move(context);
            return SurfaceId{.index = index, .generation = _surfaces[index].generation};
        }
    }

    _surfaces.push_back(SurfaceSlot{.context = std::move(context), .generation = _nextSurfaceGeneration++});
    return SurfaceId{.index = static_cast<uint32_t>(_surfaces.size() - 1), .generation = _surfaces.back().generation};
}

void VulkanRender::createFrameGpuTimingResources()
{
    _lastCompletedFrameGpuTimeMs = 0.0f;
    _gpuTimestampPeriodNs        = 0.0f;
    _bFrameGpuTimingSupported    = false;
    _frameGpuTimingValid.assign(kFramesInFlight, 0);

    if (getDevice() == VK_NULL_HANDLE || !_pfnCmdResetQueryPool) {
        return;
    }

    uint32_t queueFamilyCount = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(m_PhysicalDevice, &queueFamilyCount, nullptr);
    std::vector<VkQueueFamilyProperties> queueFamilies(queueFamilyCount);
    vkGetPhysicalDeviceQueueFamilyProperties(m_PhysicalDevice, &queueFamilyCount, queueFamilies.data());

    if (_graphicsQueueFamily.queueFamilyIndex < 0 || static_cast<uint32_t>(_graphicsQueueFamily.queueFamilyIndex) >= queueFamilies.size()) {
        return;
    }

    const VkQueueFamilyProperties& graphicsQueueFamily = queueFamilies[_graphicsQueueFamily.queueFamilyIndex];
    if (graphicsQueueFamily.timestampValidBits == 0 || _physicalDeviceProperties.limits.timestampPeriod <= 0.0f) {
        return;
    }

    VkQueryPoolCreateInfo queryPoolCI{
        .sType              = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO,
        .pNext              = nullptr,
        .flags              = 0,
        .queryType          = VK_QUERY_TYPE_TIMESTAMP,
        .queryCount         = kFramesInFlight * 2,
        .pipelineStatistics = 0,
    };

    VkResult ret = vkCreateQueryPool(getDevice(), &queryPoolCI, getAllocator(), &_frameGpuTimestampQueryPool);
    if (ret != VK_SUCCESS) {
        YA_CORE_WARN("Failed to create frame GPU timestamp query pool: {}", static_cast<int32_t>(ret));
        return;
    }

    _gpuTimestampPeriodNs     = _physicalDeviceProperties.limits.timestampPeriod;
    _bFrameGpuTimingSupported = true;
}

void VulkanRender::captureSelectedDeviceInfo()
{
    const uint32_t deviceApi = _physicalDeviceProperties.apiVersion;
    _selectedDeviceInfo.name = _physicalDeviceProperties.deviceName;
    _selectedDeviceInfo.apiVersion =
        std::format("Vulkan {}.{}.{}", VK_VERSION_MAJOR(deviceApi), VK_VERSION_MINOR(deviceApi), VK_VERSION_PATCH(deviceApi));

    // Driver name / info are core properties from 1.2; before that only the
    // vendor-encoded driverVersion exists.
    if (apiVersion >= VK_API_VERSION_1_2 && deviceApi >= VK_API_VERSION_1_2) {
        VkPhysicalDeviceDriverProperties driverProperties{
            .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES,
        };
        VkPhysicalDeviceProperties2 properties2{
            .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,
            .pNext = &driverProperties,
        };
        vkGetPhysicalDeviceProperties2(m_PhysicalDevice, &properties2);
        _selectedDeviceInfo.driver = std::format("{} {}", driverProperties.driverName, driverProperties.driverInfo);
    }
    else {
        _selectedDeviceInfo.driver = std::format("driverVersion 0x{:08x}", _physicalDeviceProperties.driverVersion);
    }
}

void VulkanRender::createGpuMemoryBenchProbe()
{
    _gpuMemoryBenchProbe = std::make_unique<GpuMemoryBenchProbe>(*this);
}

FGpuMemoryStats VulkanRender::getGpuMemoryStats() const
{
    FGpuMemoryStats stats;
    if (_vmaAllocator == VK_NULL_HANDLE) {
        // No allocator: not "zero memory", but "cannot answer".
        return stats;
    }

    stats.bSupported = true;
    _gpuMemory.fillByClass(stats.byClass);

    // `vmaGetHeapBudgets` wants room for every heap of the physical device.
    VmaBudget heapBudgets[VK_MAX_MEMORY_HEAPS]{};
    vmaGetHeapBudgets(_vmaAllocator, heapBudgets);

    const uint32_t heapCount = _physicalMemoryProperties.memoryHeapCount;
    stats.heaps.reserve(heapCount);
    for (uint32_t heapIndex = 0; heapIndex < heapCount; ++heapIndex) {
        const VmaBudget& budget = heapBudgets[heapIndex];
        stats.heaps.push_back(FGpuMemoryHeapBudget{
            .heapIndex       = heapIndex,
            .budgetBytes     = budget.budget,
            .usageBytes      = budget.usage,
            .allocationBytes = budget.statistics.allocationBytes,
            .blockBytes      = budget.statistics.blockBytes,
        });
    }
    return stats;
}

void VulkanRender::releaseFrameGpuTimingResources()
{
    _frameGpuTimingValid.clear();
    _bFrameGpuTimingSupported    = false;
    _gpuTimestampPeriodNs        = 0.0f;
    _lastCompletedFrameGpuTimeMs = 0.0f;

    if (_frameGpuTimestampQueryPool != VK_NULL_HANDLE && getDevice() != VK_NULL_HANDLE) {
        vkDestroyQueryPool(getDevice(), _frameGpuTimestampQueryPool, getAllocator());
        _frameGpuTimestampQueryPool = VK_NULL_HANDLE;
    }
}

void VulkanRender::updateCompletedFrameGpuTiming()
{
    const uint32_t frameIdx = frameTimingSlot();
    if (!_bFrameGpuTimingSupported || _frameGpuTimestampQueryPool == VK_NULL_HANDLE || frameIdx >= _frameGpuTimingValid.size() || !_frameGpuTimingValid[frameIdx]) {
        return;
    }

    uint64_t timestamps[2] = {};
    VkResult ret           = vkGetQueryPoolResults(
        getDevice(),
        _frameGpuTimestampQueryPool,
        frameIdx * 2,
        2,
        sizeof(timestamps),
        timestamps,
        sizeof(uint64_t),
        VK_QUERY_RESULT_64_BIT);
    if (ret != VK_SUCCESS) {
        return;
    }

    _frameGpuTimingValid[frameIdx] = 0;
    if (timestamps[1] < timestamps[0]) {
        return;
    }

    const double deltaTimestamp  = static_cast<double>(timestamps[1] - timestamps[0]);
    _lastCompletedFrameGpuTimeMs = static_cast<float>((deltaTimestamp * static_cast<double>(_gpuTimestampPeriodNs)) / 1000000.0);
}

void VulkanRender::createPassGpuTimingResources()
{
    _passGpuTimingQueryCount = 0;
    _passGpuTimingNames.clear();
    _completedPassGpuTimesMs.clear();

    if (getDevice() == VK_NULL_HANDLE || !_pfnCmdResetQueryPool) {
        return;
    }
    if (!_bFrameGpuTimingSupported) {
        // Same device limits govern both rings; without timestamps there is
        // nothing to time per pass either.
        return;
    }

    VkQueryPoolCreateInfo queryPoolCI{
        .sType              = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO,
        .pNext              = nullptr,
        .flags              = 0,
        .queryType          = VK_QUERY_TYPE_TIMESTAMP,
        .queryCount         = kMaxGpuPassesPerFrame * 2,
        .pipelineStatistics = 0,
    };

    const VkResult ret = vkCreateQueryPool(getDevice(), &queryPoolCI, getAllocator(), &_passGpuTimestampQueryPool);
    if (ret != VK_SUCCESS) {
        YA_CORE_WARN("Failed to create pass GPU timestamp query pool: {}", static_cast<int32_t>(ret));
        return;
    }
}

void VulkanRender::releasePassGpuTimingResources()
{
    _passGpuTimingQueryCount = 0;
    _passGpuTimingNames.clear();
    _completedPassGpuTimesMs.clear();

    if (_passGpuTimestampQueryPool != VK_NULL_HANDLE && getDevice() != VK_NULL_HANDLE) {
        vkDestroyQueryPool(getDevice(), _passGpuTimestampQueryPool, getAllocator());
        _passGpuTimestampQueryPool = VK_NULL_HANDLE;
    }
}

uint32_t VulkanRender::beginPassGpuTimingQuery(VkCommandBuffer commandBuffer, const char* passName)
{
    if (_passGpuTimestampQueryPool == VK_NULL_HANDLE || !passName || !commandBuffer) {
        return kInvalidPassQueryIndex;
    }

    const bool bFirstBracketOfFrame = _passGpuTimingQueryCount == 0;
    if (_passGpuTimingQueryCount >= kMaxGpuPassesPerFrame * 2) {
        static bool bWarned = false;
        if (!bWarned) {
            bWarned = true;
            YA_CORE_WARN("Pass GPU timing cap ({}) reached; further passes are untimed", kMaxGpuPassesPerFrame);
        }
        return kInvalidPassQueryIndex;
    }

    if (bFirstBracketOfFrame) {
        // The pool holds exactly one frame's queries: the previous frame's
        // were read back (or deliberately dropped) by
        // `updateCompletedPassGpuTiming` before this frame records, so the
        // whole pool resets inside the first command buffer that uses it.
        _pfnCmdResetQueryPool(commandBuffer,
                              _passGpuTimestampQueryPool,
                              0,
                              kMaxGpuPassesPerFrame * 2);
    }

    const uint32_t queryBase = _passGpuTimingQueryCount;
    _passGpuTimingQueryCount += 2;
    _passGpuTimingNames.emplace(queryBase, passName);
    return queryBase;
}

void VulkanRender::updateCompletedPassGpuTiming()
{
    // Called after this frame's fence wait, so the previous frame's bracket
    // queries (the ring keeps exactly one frame's worth) have completed. The
    // bookkeeping is dropped either way: the pool holds one frame's worth of
    // queries, so a window that could not be read is finished, not pending.
    const uint32_t queryCount = _passGpuTimingQueryCount;
    if (_passGpuTimestampQueryPool == VK_NULL_HANDLE || queryCount == 0) {
        _passGpuTimingQueryCount = 0;
        _passGpuTimingNames.clear();
        return;
    }

    // PARTIAL so one pass whose timestamp never landed costs only that pass
    // instead of voiding the whole frame's readback. A query nothing wrote
    // reads back as 0, which is the availability signal here: MoltenVK fills the
    // WITH_AVAILABILITY array with zeros for queries that did complete, so the
    // flags cannot be the gate.
    std::vector<uint64_t> timestamps(queryCount);
    const VkResult       ret = vkGetQueryPoolResults(
        getDevice(),
        _passGpuTimestampQueryPool,
        0,
        queryCount,
        timestamps.size() * sizeof(uint64_t),
        timestamps.data(),
        sizeof(uint64_t),
        VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_PARTIAL_BIT);

    if (ret == VK_SUCCESS || ret == VK_NOT_READY) {
        _completedPassGpuTimesMs.clear();
        for (const auto& [queryBase, name] : _passGpuTimingNames) {
            if (queryBase + 1 >= queryCount) {
                continue;
            }
            const uint64_t startTimestamp = timestamps[queryBase];
            const uint64_t endTimestamp   = timestamps[queryBase + 1];
            if (startTimestamp == 0 || endTimestamp == 0 || endTimestamp < startTimestamp) {
                continue;
            }
            const double deltaTimestamp = static_cast<double>(endTimestamp - startTimestamp);
            _completedPassGpuTimesMs[name] =
                static_cast<float>((deltaTimestamp * static_cast<double>(_gpuTimestampPeriodNs)) / 1000000.0);
        }
    }

    _passGpuTimingQueryCount = 0;
    _passGpuTimingNames.clear();
}



const VkAllocationCallbacks* VulkanRender::getAllocator()
{
    // static VkAllocationCallbacks allocator{
    //     .pUserData     = nullptr,
    //     .pfnAllocation = [](void *pUserData, size_t size, size_t alignment, VkSystemAllocationScope allocationScope) -> void * {
    //     },
    //     .pfnReallocation = [](void *pUserData, void *pOriginal, size_t size, size_t alignment, VkSystemAllocationScope allocationScope) -> void * {
    //         if (pOriginal) {
    //             free(pOriginal);
    //         }
    //         return aligned_alloc(alignment, size);
    //     },
    //     .pfnFree          = [](void *pUserData, void *pMemory) {
    //         if (pMemory) {
    //             free(pMemory);
    //         } },
    //     .pfnInternalAlloc = nullptr,
    //     .pfnInternalFree  = nullptr,
    // };
    return VK_NULL_HANDLE;
}



// MARK: Frame
void VulkanRender::beginRecordedFrame()
{
    ++_frameIndex;

    // Per-frame counters: whatever was recorded since the previous frame is
    // about to be read by whoever samples them, so this frame starts from zero.
    // The reset lives here rather than in the sampler because this is the one
    // frame boundary every host already runs -- game runtime and both GUI host
    // shapes -- so the counters never accumulate unboundedly when nothing is
    // sampling, and a reader sees exactly the frame it just recorded.
    resetRenderCounters();

    // Wait the fence of the slot this frame is about to use: that is the frame
    // whose transient GPU resources, command buffer and per-surface semaphores
    // this frame will reuse. Waiting here -- not inside a window's acquire -- is
    // what makes "this frame's work finished" a fact about the frame, so a frame
    // with no presentable window (or no work at all) still retires it.
    const uint32_t slot = static_cast<uint32_t>(_frameIndex % kFramesInFlight);
    if (slot < _frameFences.size() && _frameFences[slot] != VK_NULL_HANDLE) {
        YA_PROFILE_SCOPE("VulkanRender::waitFrameFence");
        VK_CALL(vkWaitForFences(m_LogicalDevice, 1, &_frameFences[slot], VK_TRUE, UINT64_MAX));
    }
    // The slot's previous frame is retired, so its timestamps are available;
    // read before this frame's beginFrameGpuTiming resets them.
    updateCompletedFrameGpuTiming();
    updateCompletedPassGpuTiming();
    // Re-armed by this frame's first submission. A frame that submits nothing
    // leaves the fence signaled for the next frame that uses the slot.
    _bFrameFenceArmed = false;

    YA_PROFILE_SCOPE("DeferredDeletionQueue::flush");
    DeferredDeletionQueue::get().flush(_frameIndex);
}

bool VulkanRender::createFrameFences()
{
    // Signaled to start, so the first frame's wait passes without a "has any
    // frame run yet" branch.
    VkFenceCreateInfo fenceInfo{
        .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO,
        .pNext = nullptr,
        .flags = VK_FENCE_CREATE_SIGNALED_BIT,
    };
    _frameFences.assign(kFramesInFlight, VK_NULL_HANDLE);
    for (uint32_t slot = 0; slot < kFramesInFlight; ++slot) {
        const VkResult ret = vkCreateFence(m_LogicalDevice, &fenceInfo, getAllocator(), &_frameFences[slot]);
        if (ret != VK_SUCCESS) {
            YA_CORE_ERROR("Failed to create the frame fence for flight slot {}: {}", slot, static_cast<int32_t>(ret));
            return false;
        }
        setDebugObjectName(VK_OBJECT_TYPE_FENCE,
                           _frameFences[slot],
                           std::format("RecordedFrameFence_{}", slot).c_str());
    }
    _bFrameFenceArmed = false;
    return true;
}

bool VulkanRender::submitFrame(const std::vector<void*>& cmdBufs,
                               const std::vector<void*>& waitSemaphores,
                               const std::vector<void*>& signalSemaphores)
{
    if (m_LogicalDevice == VK_NULL_HANDLE || _frameFences.empty()) {
        return false;
    }
    const uint32_t slot = static_cast<uint32_t>(_frameIndex % kFramesInFlight);
    if (slot >= _frameFences.size() || _frameFences[slot] == VK_NULL_HANDLE) {
        return false;
    }

    // The first submission of this frame re-arms the slot's fence; later ones in
    // the same frame reference the same fence, which the spec signals once all of
    // them complete. Resetting it a second time would clear the first submit's
    // pending signal, which is why the arming is once per frame.
    if (!_bFrameFenceArmed) {
        VK_CALL(vkResetFences(m_LogicalDevice, 1, &_frameFences[slot]));
        _bFrameFenceArmed = true;
    }

    submitToQueue(cmdBufs, waitSemaphores, signalSemaphores, _frameFences[slot]);
    return true;
}

void VulkanRender::beginFrameGpuTiming(CommandBuffer* commandBuffer)
{
    if (!_bFrameGpuTimingSupported || !commandBuffer || _frameGpuTimestampQueryPool == VK_NULL_HANDLE) {
        return;
    }

    const VkCommandBuffer vkCommandBuffer = commandBuffer->getHandleAs<VkCommandBuffer>();
    if (vkCommandBuffer == VK_NULL_HANDLE) {
        return;
    }

    const uint32_t frameIdx               = frameTimingSlot();
    const uint32_t queryBase              = frameIdx * 2;
    _frameGpuTimingValid[frameIdx]        = 0;
    _pfnCmdResetQueryPool(vkCommandBuffer, _frameGpuTimestampQueryPool, queryBase, 2);
    vkCmdWriteTimestamp(vkCommandBuffer,
                        VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                        _frameGpuTimestampQueryPool,
                        queryBase);
}

void VulkanRender::endFrameGpuTiming(CommandBuffer* commandBuffer)
{
    if (!_bFrameGpuTimingSupported || !commandBuffer || _frameGpuTimestampQueryPool == VK_NULL_HANDLE) {
        return;
    }

    const VkCommandBuffer vkCommandBuffer = commandBuffer->getHandleAs<VkCommandBuffer>();
    if (vkCommandBuffer == VK_NULL_HANDLE) {
        return;
    }

    const uint32_t frameIdx  = frameTimingSlot();
    const uint32_t queryBase = frameIdx * 2;
    vkCmdWriteTimestamp(vkCommandBuffer,
                        VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
                        _frameGpuTimestampQueryPool,
                        queryBase + 1);
    _frameGpuTimingValid[frameIdx] = 1;
}

SurfaceId VulkanRender::createSurfaceContext(INativePresentationSurface& window, const SwapchainCreateInfo& swapchainCI)
{
    auto context = std::make_unique<VulkanRenderSurfaceContext>();
    if (!context->init(this, window, swapchainCI)) {
        return {};
    }
    return registerSurface(std::move(context));
}

IRenderSurfaceContext* VulkanRender::findSurface(SurfaceId id) const
{
    if (id.index >= _surfaces.size()) {
        return nullptr;
    }
    const SurfaceSlot& slot = _surfaces[id.index];
    // A generation mismatch means this id names a surface that was released;
    // answering with the slot's current tenant would present to the wrong
    // window, so it answers nothing.
    if (slot.generation == 0 || slot.generation != id.generation) {
        return nullptr;
    }
    return slot.context.get();
}

IRenderSurfaceContext* VulkanRender::findSurface(INativePresentationSurface& window) const
{
    return findSurface(findSurfaceId(window));
}

SurfaceId VulkanRender::findSurfaceId(INativePresentationSurface& window) const
{
    for (uint32_t index = 0; index < _surfaces.size(); ++index) {
        const SurfaceSlot& slot = _surfaces[index];
        if (slot.generation != 0 && slot.context && slot.context->getSurface() == &window) {
            return SurfaceId{.index = index, .generation = slot.generation};
        }
    }
    return {};
}

SurfaceId VulkanRender::findSurfaceId(const IRenderSurfaceContext& surface) const
{
    for (uint32_t index = 0; index < _surfaces.size(); ++index) {
        const SurfaceSlot& slot = _surfaces[index];
        if (slot.generation != 0 && slot.context.get() == &surface) {
            return SurfaceId{.index = index, .generation = slot.generation};
        }
    }
    return {};
}

bool VulkanRender::destroySurfaceContext(SurfaceId id)
{
    if (id.index >= _surfaces.size()) {
        return false;
    }
    SurfaceSlot& slot = _surfaces[id.index];
    if (slot.generation == 0 || slot.generation != id.generation) {
        return false;
    }
    // The context's own teardown waits its fences and releases its swapchain
    // and sync before the slot is handed back.
    slot.context.reset();
    slot.generation = 0;
    return true;
}

void VulkanRender::submitToQueue(
    const std::vector<void*>& cmdBufs,
    const std::vector<void*>& waitSemaphores,
    const std::vector<void*>& signalSemaphores,
    void*                     fence)
{
    std::vector<VkSemaphore> vkWaitSemaphores;
    std::vector<VkSemaphore> vkSignalSemaphores;

    vkWaitSemaphores.reserve(waitSemaphores.size());
    for (auto sem : waitSemaphores) {
        vkWaitSemaphores.push_back(static_cast<VkSemaphore>(sem));
    }

    vkSignalSemaphores.reserve(signalSemaphores.size());
    for (auto sem : signalSemaphores) {
        vkSignalSemaphores.push_back(static_cast<VkSemaphore>(sem));
    }

    queueBeginLabel("GraphicsSubmit");
    _graphicsQueues[0].submit(
        cmdBufs.data(),
        cmdBufs.size(),
        vkWaitSemaphores,
        vkSignalSemaphores,
        fence ? static_cast<VkFence>(fence) : VK_NULL_HANDLE);
    queueEndLabel();
}

void VulkanRender::queueBeginLabel(const char* labelName, const float* colorRGBA)
{
    if (!_pfnQueueBeginDebugUtilsLabelEXT || _graphicsQueues.empty() || !labelName) {
        return;
    }

    VkDebugUtilsLabelEXT label{
        .sType      = VK_STRUCTURE_TYPE_DEBUG_UTILS_LABEL_EXT,
        .pNext      = nullptr,
        .pLabelName = labelName,
    };
    if (colorRGBA) {
        std::memcpy(label.color, colorRGBA, sizeof(label.color));
    }
    _pfnQueueBeginDebugUtilsLabelEXT(_graphicsQueues[0].getHandle(), &label);
}

void VulkanRender::queueEndLabel()
{
    if (!_pfnQueueEndDebugUtilsLabelEXT || _graphicsQueues.empty()) {
        return;
    }
    _pfnQueueEndDebugUtilsLabelEXT(_graphicsQueues[0].getHandle());
}

void* VulkanRender::createSemaphore(const char* debugName)
{
    VkSemaphoreCreateInfo semaphoreInfo{
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,
        .pNext = nullptr,
        .flags = 0,
    };

    VkSemaphore semaphore = VK_NULL_HANDLE;
    VkResult    ret       = vkCreateSemaphore(getDevice(), &semaphoreInfo, getAllocator(), &semaphore);
    YA_CORE_ASSERT(ret == VK_SUCCESS, "Failed to create semaphore! Result: {}", ret);

    if (debugName && bSupportDebugUtils) {
        setDebugObjectName(VK_OBJECT_TYPE_SEMAPHORE, semaphore, debugName);
    }

    return semaphore;
}

void VulkanRender::destroySemaphore(void* semaphore)
{
    if (semaphore) {
        vkDestroySemaphore(getDevice(), static_cast<VkSemaphore>(semaphore), getAllocator());
    }
}

void* VulkanRender::createFence(const char* debugName)
{
    VkFenceCreateInfo fenceInfo{
        .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO,
        .pNext = nullptr,
        .flags = 0,
    };

    VkFence  fence = VK_NULL_HANDLE;
    VkResult ret   = vkCreateFence(getDevice(), &fenceInfo, getAllocator(), &fence);
    YA_CORE_ASSERT(ret == VK_SUCCESS, "Failed to create fence! Result: {}", ret);

    if (debugName && bSupportDebugUtils) {
        setDebugObjectName(VK_OBJECT_TYPE_FENCE, fence, std::string(debugName));
    }

    return fence;
}

void VulkanRender::waitFence(void* fence)
{
    if (!fence) {
        return;
    }
    VkFence vkFence = static_cast<VkFence>(fence);
    vkWaitForFences(getDevice(), 1, &vkFence, VK_TRUE, UINT64_MAX);
    vkResetFences(getDevice(), 1, &vkFence);
}

void VulkanRender::destroyFence(void* fence)
{
    if (fence) {
        vkDestroyFence(getDevice(), static_cast<VkFence>(fence), getAllocator());
    }
}

int32_t VulkanRender::getMemoryIndex(VkMemoryPropertyFlags properties, uint32_t memoryTypeBits) const
{
    if (_physicalMemoryProperties.memoryTypeCount == 0) {
        YA_CORE_ERROR("Physical device has no memory types!");
        return -1;
    }

    for (uint32_t i = 0; i < _physicalMemoryProperties.memoryTypeCount; ++i) {
        if ((memoryTypeBits & (1 << i)) && // Check if the bit is set
            (_physicalMemoryProperties.memoryTypes[i].propertyFlags & properties) == properties) {
            return static_cast<int32_t>(i);
        }
    }

    YA_CORE_ERROR("No suitable memory type found for properties: {} and memoryTypeBits: {}", (uint32_t)properties, memoryTypeBits);
    return -1;
}

void VulkanRender::initStartupSurfaces(const RenderCreateInfo& ci)
{
    _startupSurfaces.clear();
    _startupSurfaces.reserve(ci.startupSurfaces.size());
    for (const StartupSurfaceDesc& desc : ci.startupSurfaces) {
        if (!desc.surface) {
            continue;
        }
        _startupSurfaces.push_back(StartupSurface{
            .target      = desc.surface,
            .swapchainCI = desc.swapchainCI,
            .surface     = VK_NULL_HANDLE,
        });
    }

    if (_startupSurfaces.empty()) {
        // A device with no window is a legal shape: offline tools render into an
        // owned image and never present. The queue plan then has no present
        // family to derive, so the graphics family doubles as the present one and
        // nothing is ever submitted to it as a presentation.
        YA_CORE_INFO("VulkanRender: no startup surfaces; creating an offscreen device");
    }

    // Instance-level requirements are the union of every startup surface's: no
    // single surface's extension list may stand in for the others'.
    onGetRequiredInstanceExtensions.set([startupSurfaces = _startupSurfaces]()
                                        {
        std::vector<DeviceFeature> extensions;
        for (const StartupSurface& startup : startupSurfaces) {
            for (const char* ext : startup.target->onGetVkInstanceExtensions()) {
                const bool bKnown = std::any_of(extensions.begin(),
                                                extensions.end(),
                                                [ext](const DeviceFeature& feature)
                                                { return feature.name == ext; });
                if (!bKnown) {
                    extensions.push_back(DeviceFeature{
                        .name      = ext,
                        .bRequired = true,
                    });
                }
            }
        }
        return extensions; });
}

void VulkanRender::trackLiveImage(VulkanImage* image)
{
    if (image == nullptr) {
        return;
    }
    std::lock_guard lock(_liveImagesMutex);
    _liveImages.insert(image);
}

void VulkanRender::untrackLiveImage(VulkanImage* image)
{
    std::lock_guard lock(_liveImagesMutex);
    _liveImages.erase(image);
}

void VulkanRender::releaseLiveImagesAtTeardown()
{
    std::vector<VulkanImage*> live;
    {
        std::lock_guard lock(_liveImagesMutex);
        live.assign(_liveImages.begin(), _liveImages.end());
        _liveImages.clear();
    }

    if (live.empty()) {
        return;
    }

    // One line, not one per resource: this is a teardown report, and the names are the point.
    std::string names;
    for (VulkanImage* image : live) {
        if (!names.empty()) {
            names += ", ";
        }
        names += image->describeForTeardown();
        image->releaseDeviceHandles();
    }
    YA_CORE_WARN("[Vulkan] teardown released {} image(s) that outlived the frame: {}", live.size(), names);
}

} // namespace ya
