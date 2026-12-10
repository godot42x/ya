#pragma once

#include <cstdlib>
#include <filesystem>
#include <string_view>

#include "Core/Base.h"

#include "Core/Delegate.h"

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <mutex>
#include <unordered_map>
#include <unordered_set>

#include <vulkan/vulkan.h>



#include "RHI/Core/Swapchain.h"
#include "RHI/Core/BuiltinTextureSource.h"
#include "RHI/Core/RenderSurfaceContext.h"
#include "RHI/Render.h"
#include "RHI/Backend/Vulkan/VulkanCommandSink.h"
#include "RHI/Backend/Vulkan/VulkanDescriptorSet.h"
#include "RHI/Backend/Vulkan/VulkanExt.h"
#include "RHI/Backend/Vulkan/VulkanPipeline.h"
#include "RHI/Backend/Vulkan/VulkanQueue.h"
#include "RHI/Backend/Vulkan/VulkanRenderPass.h"
#include "RHI/Backend/Vulkan/VulkanSwapChain.h"
#include "RHI/Backend/Vulkan/VulkanRenderSurfaceContext.h"
#include "RHI/Backend/Vulkan/VulkanRenderResourceFactory.h"
#include "RHI/Backend/Vulkan/VulkanUtils.h"



#include <RHI/Shader.h>

#include "RHI/Backend/Vulkan/VulkanMemoryAllocator.h"


#define panic(...) YA_CORE_ASSERT(false, __VA_ARGS__);

namespace ya
{

struct VulkanImage;

struct VulkanSampler;

/// Publishes this device's GPU memory facts to the `gpu_memory` benchmark
/// section for as long as the device exists. Defined in VulkanRender.cpp so
/// the benchmark headers stay out of this one: the device owns the numbers,
/// but no consumer of `VulkanRender` needs to know how they are reported.
struct GpuMemoryBenchProbe;

// Forward declarations

extern VkObjectType toVk(ERenderObject type);

struct QueueFamilyIndices
{
    int32_t queueFamilyIndex = -1; // Graphics queue family index
    int32_t queueCount       = -1;
};

struct PhysicalDeviceCandidate
{
    VkPhysicalDevice           device           = VK_NULL_HANDLE;
    QueueFamilyIndices         graphicsQueue    = {};
    QueueFamilyIndices         presentQueue     = {};
    VkPhysicalDeviceProperties properties       = {};
    uint32_t                   queueFamilyCount = 0;
    int                        score            = 0;
};

struct YA_RHI_VULKAN_API VulkanRender : public IRender
{
    friend struct VulkanUtils;
    friend struct VulkanRenderPass;
    friend struct VulkanRenderSurfaceContext;
    /// Records the pass-timing query pairs; reads the device's private pool and
    /// cap while doing so.
    friend class VulkanCommandSink;

    const std::vector<ya::DeviceFeature> _instanceLayers           = {};
    const std::vector<ya::DeviceFeature> _instanceValidationLayers = {
        {.name = "VK_LAYER_KHRONOS_validation", .bRequired = true}, // "VK_LAYER_KHRONOS_validation"
    };
    std::vector<ya::DeviceFeature> _instanceExtensions = {
        {.name = VK_KHR_SURFACE_EXTENSION_NAME, .bRequired = true}, // "VK_KHR_surface"
#ifdef __APPLE__
        {VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME, true},
#endif
    };

    const std::vector<ya::DeviceFeature> _deviceLayers = {
        // {"VK_LAYER_KHRONOS_validation", false}, // Make validation layer optional
    };
    
    std::vector<ya::DeviceFeature> _deviceExtensions = {
        {.name = VK_KHR_SWAPCHAIN_EXTENSION_NAME, .bRequired = true},                 // "VK_KHR_swapchain"
        {.name = VK_EXT_EXTENDED_DYNAMIC_STATE_EXTENSION_NAME, .bRequired = false},   // "VK_EXT_extended_dynamic_state" for cull mode (pre-1.3 devices)
        {.name = VK_EXT_EXTENDED_DYNAMIC_STATE_3_EXTENSION_NAME, .bRequired = false}, // "VK_EXT_extended_dynamic_state3" for polygon mode
        // Process-wide memory budget / usage per heap. Without it the allocator
        // can only report its own block bytes, so GPU memory reporting degrades
        // from "what the process holds" to "what this allocator took".
        {.name = VK_EXT_MEMORY_BUDGET_EXTENSION_NAME, .bRequired = false},
#ifdef VK_EXT_MESH_SHADER_EXTENSION_NAME
        {.name = VK_EXT_MESH_SHADER_EXTENSION_NAME, .bRequired = false},
#endif
    };
    // Validation on in debug builds; off for releasedbg/profile/release --
    // a loaded layer validates every draw and turns profile-mode numbers into
    // noise (Meshes_10000 measured ~20x under a loaded layer). The OBS check
    // additionally disables it wherever it would otherwise be on.
    static constexpr bool kDefaultEnableValidationLayers =
#if defined(YA_BUILD_MODE_DEBUG)
        true;
#else
        false;
#endif
    /// The build default, overridable per run. A release build keeps the layer off
    /// because it makes profile numbers noise, which used to leave a diagnosis with no
    /// way in short of reconfiguring the build -- and "no VUID" then read as evidence
    /// when no layer was loaded at all. `YA_VULKAN_VALIDATION=1` turns it on for one run.
    static bool validationLayerRequested()
    {
        if (const char* requested = std::getenv("YA_VULKAN_VALIDATION"); requested != nullptr) {
            return requested[0] == '1' || requested[0] == 't' || requested[0] == 'T';
        }
        return kDefaultEnableValidationLayers;
    }
    const bool m_EnableValidationLayers = validationLayerRequested(); // Will be disabled automatically if OBS is detected

    bool bSupportDebugUtils       = false; // Whether VK_EXT_DEBUG_UTILS_EXTENSION_NAME is supported
    bool bSupportsGeometryShader  = false;
    bool bSupportsExtendedDynamicState = false; // CULL_MODE dynamic state legal (1.3 core or extension enabled)
    RenderCapabilities _capabilities{};

  private:

    uint32_t apiVersion = 0;

    VkInstance   _instance;

    /// One window whose present requirements were known before this device
    /// existed (see `RenderCreateInfo::startupSurfaces`). The device creates
    /// the VkSurfaceKHR here -- before device pick, because present support is
    /// what the queue plan is chosen from -- and owns it until teardown; the
    /// surface context that presents through it does not.
    struct StartupSurface
    {
        INativePresentationSurface* target = nullptr;
        SwapchainCreateInfo         swapchainCI{};
        VkSurfaceKHR                surface = VK_NULL_HANDLE;
    };

    /// One registry slot of this device's surface set. `generation == 0` marks
    /// the slot free, so an id held across a destroy fails to resolve instead
    /// of naming whatever registered into the slot next.
    struct SurfaceSlot
    {
        std::unique_ptr<VulkanRenderSurfaceContext> context;
        uint32_t                                    generation = 0;
    };

    std::vector<StartupSurface> _startupSurfaces;
    std::vector<SurfaceSlot>    _surfaces;
    uint32_t                    _nextSurfaceGeneration = 1;

    /// When `startupSurfaces` is empty the device exists to produce offscreen
    /// work only: no window, no swapchain, no present family.
    [[nodiscard]] bool hasStartupSurfaces() const { return !_startupSurfaces.empty(); }
    /// Register an already-built context and hand back its id. Appends to a free
    /// slot when there is one, so a window opened and closed repeatedly does not
    /// grow the registry without bound.
    SurfaceId registerSurface(std::unique_ptr<VulkanRenderSurfaceContext> context);

    QueueFamilyIndices _graphicsQueueFamily;
    QueueFamilyIndices _presentQueueFamily;



    VkPhysicalDevice                 m_PhysicalDevice = VK_NULL_HANDLE;
    VkPhysicalDeviceProperties       _physicalDeviceProperties{};
    VkPhysicalDeviceMemoryProperties _physicalMemoryProperties;

    std::vector<PhysicalDeviceCandidate> _deviceCandidates;

    RenderDeviceInfo _selectedDeviceInfo;

    VkDevice     m_LogicalDevice = VK_NULL_HANDLE;
    VmaAllocator _vmaAllocator   = VK_NULL_HANDLE;

    /// Owned images register here for as long as their VkImage exists. The teardown drains this
    /// set and releases what is left, by name, while the device can still take the call: an owner
    /// outliving the frame would otherwise free device memory through a destroyed device.
    std::mutex                       _liveImagesMutex;
    std::unordered_set<VulkanImage*> _liveImages;

    /// Running per-class totals of every allocation the allocator handed out
    /// and has not taken back. Lives next to the allocator because that is the
    /// only place that knows both halves of the fact: images and buffers report
    /// their size here on create and release it on destroy.
    GpuMemoryAccount _gpuMemory;

    /// The device publishes those totals to the benchmark aggregator itself:
    /// the numbers are the device's, so the device registers the source that
    /// reports them and every host running a benchmark gets them. Outside a
    /// sampling window the aggregator never calls it.
    std::unique_ptr<GpuMemoryBenchProbe> _gpuMemoryBenchProbe;



    bool                     bOnlyOnePresentQueue = false;
    std::vector<VulkanQueue> _presentQueues;
    std::vector<VulkanQueue> _graphicsQueues;

    // owning to logical device
    std::unique_ptr<VulkanCommandPool> _graphicsCommandPool = nullptr;
    std::unique_ptr<VulkanCommandPool> _presentCommandPool  = nullptr;
    VkPipelineCache                    _pipelineCache       = VK_NULL_HANDLE;
    /// Where this device's blob lives: read in createPipelineCache, written on shutdown.
    std::filesystem::path              _pipelineCachePath;
    VkDescriptorPool                   _descriptorPool      = VK_NULL_HANDLE;

    std::unique_ptr<VulkanDebugUtils>     _debugUtils       = nullptr;
    VulkanDescriptorHelper*               _descriptorHelper = nullptr; // Raw pointer to avoid incomplete type issue
    std::unique_ptr<VulkanRenderResourceFactory> _resourceFactory = nullptr;

    PFN_vkQueueBeginDebugUtilsLabelEXT _pfnQueueBeginDebugUtilsLabelEXT = nullptr;
    PFN_vkQueueEndDebugUtilsLabelEXT   _pfnQueueEndDebugUtilsLabelEXT   = nullptr;
    PFN_vkCmdResetQueryPool            _pfnCmdResetQueryPool            = nullptr;


    // std::unordered_map<std::string, VkSampler> _samplers; // sampler name -> sampler

    // Host-injected shader compile/cache service (see IRender::setShaderStorage).
    std::shared_ptr<ShaderStorage> _shaderStorage = nullptr;
    // Graphics cards excluded from device selection (host-provided via RenderCreateInfo).
    std::vector<std::string> _disabledGraphicsCards;
    // Monotonic recorded-frame generation. Advanced once per frame by
    // `beginRecordedFrame()`, and the only clock deferred deletion and the GPU
    // timing ring use (see IRender::recordedFrameIndex).
    uint64_t _frameIndex = 0;
    /// One fence per flight slot: this frame's GPU work is done when they all
    /// are. It lives on the DEVICE because "has this frame finished" is a fact
    /// about the frame, not about whichever window happened to present -- a
    /// frame that presents two windows submits work for both under this fence,
    /// and a frame that presents nothing still has one.
    std::vector<VkFence> _frameFences;
    /// Whether the current frame has already re-armed its slot's fence. The
    /// first `submitFrame` of a frame resets it; a frame that never submits
    /// leaves it signaled, so the next frame's wait passes instead of hanging.
    bool _bFrameFenceArmed = false;
    // Every sampler created through this render's factory, kept alive until
    // device teardown so handles are released before the device dies (some
    // owners may outlive the device via static destruction).
    std::vector<std::weak_ptr<VulkanSampler>> _trackedSamplers;

    VkQueryPool               _frameGpuTimestampQueryPool  = VK_NULL_HANDLE;
    float                     _gpuTimestampPeriodNs        = 0.0f;
    float                     _lastCompletedFrameGpuTimeMs = 0.0f;
    bool                      _bFrameGpuTimingSupported    = false;
    std::vector<uint8_t>      _frameGpuTimingValid;

    /// Pass-level GPU timing, independent of the whole-frame pool so its query
    /// count can grow with a graph without disturbing the 2-query frame ring.
    /// `kMaxGpuPassesPerFrame` bounds one frame's pass brackets; a frame with
    /// more passes than the cap records draws without timing them (WARN once).
    static constexpr uint32_t kMaxGpuPassesPerFrame  = 256;
    static constexpr uint32_t kInvalidPassQueryIndex = ~0u;
    VkQueryPool               _passGpuTimestampQueryPool = VK_NULL_HANDLE;
    /// Passes bracketed so far this frame, as query-pair bases (`base`, then
    /// `base + 1`). Doubles as "this frame has pass work to read back".
    std::unordered_map<uint32_t, std::string> _passGpuTimingNames;
    uint32_t                  _passGpuTimingQueryCount   = 0;
    std::unordered_map<std::string, float>    _completedPassGpuTimesMs;

    /// Which slot of the GPU-timing query ring the current frame owns. Indexed
    /// by the recorded-frame generation, so the readback at the start of frame
    /// N+1 reads what frame N wrote without asking any window which frame it is
    /// on (it used to ask the primary surface's acquire-slot counter, which is
    /// a swapchain detail and only ever 0 while one frame is in flight).
    [[nodiscard]] uint32_t frameTimingSlot() const
    {
        return static_cast<uint32_t>(_frameIndex % kFramesInFlight);
    }


  public:
    /// Extensions every startup surface needs at instance level (unioned: there
    /// is no single window whose requirements the instance may satisfy alone).
    Delegate<std::vector<DeviceFeature>()> onGetRequiredInstanceExtensions;

  public:

    // Both out of line: the class owns members whose types are private to the
    // .cpp (the benchmark probe), so their destructor must not be instantiated
    // from a header every consumer includes.
    VulkanRender();
    ~VulkanRender(); // Need definition in .cpp to properly destroy unique_ptr<VulkanDescriptor>

    bool init(const ya::RenderCreateInfo& ci) override
    {
        IRender::init(ci);
        YA_PROFILE_FUNCTION_LOG();
        _disabledGraphicsCards = ci.disabledGraphicsCards;

        bool success = initInternal(ci);
        YA_CORE_ASSERT(success, "Failed to initialize Vulkan render!");

        _resourceFactory = std::make_unique<VulkanRenderResourceFactory>(this);

        return true;
    }
    void destroy() override
    {
        destroyInternal();
    }

    void setShaderStorage(std::shared_ptr<ShaderStorage> shaderStorage) override { _shaderStorage = std::move(shaderStorage); }
    std::shared_ptr<ShaderStorage> getShaderStorage() override { return _shaderStorage; }

    /// The physical device the logical device was created on.
    [[nodiscard]] RenderDeviceInfo getDeviceInfo() const override { return _selectedDeviceInfo; }

    /// Per-class bytes of every live allocation of this device, plus each
    /// memory heap's budget and usage as the allocator reports them.
    [[nodiscard]] FGpuMemoryStats getGpuMemoryStats() const override;

    /// Charge / release one allocation to this device's per-class account.
    /// Images and buffers call these as they come and go; the account is what
    /// `getGpuMemoryStats` reads, so no report ever walks the resource set.
    void trackGpuMemory(EGpuMemoryClass::T memoryClass, uint64_t bytes) { _gpuMemory.track(memoryClass, bytes); }
    void releaseGpuMemory(EGpuMemoryClass::T memoryClass, uint64_t bytes) { _gpuMemory.release(memoryClass, bytes); }

    void trackSampler(const std::shared_ptr<VulkanSampler>& sampler) { _trackedSamplers.emplace_back(sampler); }
    void releaseTrackedSamplers();

    SurfaceId createSurfaceContext(INativePresentationSurface& window, const SwapchainCreateInfo& swapchainCI) override;
    [[nodiscard]] IRenderSurfaceContext* findSurface(SurfaceId id) const override;
    [[nodiscard]] IRenderSurfaceContext* findSurface(INativePresentationSurface& window) const override;
    [[nodiscard]] SurfaceId              findSurfaceId(INativePresentationSurface& window) const override;
    [[nodiscard]] SurfaceId              findSurfaceId(const IRenderSurfaceContext& surface) const override;
    bool                                 destroySurfaceContext(SurfaceId id) override;

    /// Frame bookkeeping for one recorded frame (see IRender::beginRecordedFrame).
    /// Was `onPrimaryPresentFenceWaited`, driven from the primary surface's
    /// begin() -- which made "how many frames have we rendered" a property of
    /// one particular window.
    void beginRecordedFrame() override;
    [[nodiscard]] uint64_t recordedFrameIndex() const override { return _frameIndex; }
    [[nodiscard]] uint32_t framesInFlight() const override { return kFramesInFlight; }

    bool submitFrame(const std::vector<void*>& cmdBufs,
                     const std::vector<void*>& waitSemaphores,
                     const std::vector<void*>& signalSemaphores) override;

    const RenderCapabilities& getCapabilities() const override { return _capabilities; }
    uint32_t getUniformBufferOffsetAlignment() const override
    {
        const auto alignment = _physicalDeviceProperties.limits.minUniformBufferOffsetAlignment;
        return alignment > 0 ? static_cast<uint32_t>(alignment) : 1u;
    }
    bool supportsGeometryShader() const override { return _capabilities.geometryShader; }

    void allocateCommandBuffers(uint32_t count, std::vector<std::shared_ptr<CommandBuffer>>& outBuffers) override;

    void submitToQueue(
        const std::vector<void*>& cmdBufs,
        const std::vector<void*>& waitSemaphores,
        const std::vector<void*>& signalSemaphores,
        void*                     fence = nullptr) override;

    float getLastCompletedFrameGpuTimeMs() const override { return _lastCompletedFrameGpuTimeMs; }

    void beginFrameGpuTiming(CommandBuffer* commandBuffer) override;
    void endFrameGpuTiming(CommandBuffer* commandBuffer) override;

    void getCompletedPassGpuTimesMs(std::unordered_map<std::string, float>& outPassTimesMs) const override
    {
        outPassTimesMs = _completedPassGpuTimesMs;
    }

    void* createSemaphore(const char* debugName = nullptr) override;
    void  destroySemaphore(void* semaphore) override;
    void  queueBeginLabel(const char* labelName, const float* colorRGBA = nullptr) override;
    void  queueEndLabel() override;

    IRenderResourceFactory*  getResourceFactory() override { return _resourceFactory.get(); }
    TextureFormatSupportInfo queryTextureFormatSupport(EFormat::T format) const override;
    bool                     isTextureFormatSupported(EFormat::T format, EImageUsage::T usage) const override;
    bool                     isImageFormatSupported(EFormat::T format,
                                                    EImageUsage::T usage,
                                                    EImageCreateFlag::T flags = EImageCreateFlag::None,
                                                    ESampleCount::T samples = ESampleCount::Sample_1) const override;
    using IRender::supportsMipGeneration;
    bool                     supportsMipGeneration(EFormat::T format) const override;

  private:
    void terminate()
    {
        destroy();
        std::exit(-1);
    }

    bool initInternal(const RenderCreateInfo& ci)
    {
        initStartupSurfaces(ci);
        if (!hasStartupSurfaces()) {
            // Nothing will be presented to, so the presentation extensions stop
            // being requirements: an offscreen device that cannot offer them is
            // still a complete device.
            for (auto& ext : _instanceExtensions) {
                if (std::string_view(ext.name).find("surface") != std::string_view::npos) {
                    ext.bRequired = false;
                }
            }
            for (auto& ext : _deviceExtensions) {
                if (std::string_view(ext.name).find("swapchain") != std::string_view::npos) {
                    ext.bRequired = false;
                }
            }
        }

        createInstance();

        createStartupSurfaceHandles();

        //  find a suitable physical device
        findPhysicalDevice();
        if (m_PhysicalDevice == VK_NULL_HANDLE) {
            terminate();
        }

        if (m_EnableValidationLayers && bSupportDebugUtils) {
            _debugUtils = std::make_unique<VulkanDebugUtils>(this);
            _debugUtils->initInstanceLevel();
            // preferred default validation layers callback
            // _debugUtils->create();
        }

        if (!createLogicDevice(1, 1)) {
            terminate();
        }

        // Initialize VK_EXT_extended_dynamic_state3 function pointer
        initExtensionFunctions();
        if (m_EnableValidationLayers && bSupportDebugUtils) {
            _debugUtils->initDeviceLevel();
        }

        if (!createCommandPool()) {
            terminate();
        }
        if (!createFrameFences()) {
            terminate();
        }
        createPipelineCache();
        if (!createStartupSurfaces()) {
            terminate();
        }
        createFrameGpuTimingResources();
        createPassGpuTimingResources();
        createGpuMemoryBenchProbe();
        return true;
    }

    // Defined in VulkanRender.cpp. Kept out of the header: the body calls
    // vmaDestroyAllocator, and an inline body here would make every TU that
    // includes VulkanRender.h reference the VMA symbol (LNK2001 across DLLs).
    void destroyInternal();

    /// Register this device's memory report with the benchmark aggregator.
    /// Defined in the .cpp because the probe's type is private to it.
    void createGpuMemoryBenchProbe();


  public:

    [[nodiscard]] uint32_t         getApiVersion() const { return apiVersion; }
    [[nodiscard]] VkInstance       getInstance() const { return _instance; }
    [[nodiscard]] VkDevice         getDevice() const { return m_LogicalDevice; }
    [[nodiscard]] VkPhysicalDevice getPhysicalDevice() const { return m_PhysicalDevice; }
    [[nodiscard]] VmaAllocator     getVmaAllocator() const { return _vmaAllocator; }

    void trackLiveImage(VulkanImage* image);
    void untrackLiveImage(VulkanImage* image);
    /// Releases every image still registered and names what outlived the frame. Runs before the
    /// allocator and device go away; the late owner then finds the handles already cleared.
    void releaseLiveImagesAtTeardown();

    [[nodiscard]] VkPipelineCache getPipelineCache() const { return _pipelineCache; }

    [[nodiscard]] bool                      isGraphicsPresentSameQueueFamily() const { return _graphicsQueueFamily.queueFamilyIndex == _presentQueueFamily.queueFamilyIndex; }
    [[nodiscard]] const QueueFamilyIndices& getGraphicsQueueFamilyInfo() const { return _graphicsQueueFamily; }
    [[nodiscard]] const QueueFamilyIndices& getPresentQueueFamilyInfo() const { return _presentQueueFamily; }

    std::vector<VulkanQueue>& getGraphicsQueues() { return _graphicsQueues; }
    std::vector<VulkanQueue>& getPresentQueues() { return _presentQueues; }

    [[nodiscard]] VulkanDebugUtils* getDebugUtils() const { return _debugUtils.get(); }

    void setDebugObjectName(VkObjectType objectType, void* objectHandle, const std::string& name)
    {
        if (getDebugUtils()) {
            getDebugUtils()->setObjectName(objectType, (uint64_t)objectHandle, name.c_str());
        }
    }

    // IRender: the backend-object name seam, so a renderer above the RHI names a
    // descriptor set without knowing which API's object type that is.
    void setDebugObjectName(ERenderObject object, void* objectHandle, const char* name) override
    {
        if (getDebugUtils() && objectHandle && name) {
            getDebugUtils()->setObjectName(toVk(object), (uint64_t)objectHandle, name);
        }
    }

    [[nodiscard]] void* getNativeDeviceHandle() const override { return (void*)m_LogicalDevice; }

    void* createFence(const char* debugName = nullptr) override;
    void  waitFence(void* fence) override;
    void  destroyFence(void* fence) override;

    void setDebugObjectSummary(VkObjectType objectType, void* objectHandle, std::string summary)
    {
        if (getDebugUtils()) {
            getDebugUtils()->setObjectSummary(objectType, reinterpret_cast<uint64_t>(objectHandle), std::move(summary));
        }
    }

    [[nodiscard]] int32_t getMemoryIndex(VkMemoryPropertyFlags properties, uint32_t memoryTypeBits) const;

    std::unique_ptr<VulkanCommandPool>::pointer getGraphicsCommandPool() const { return _graphicsCommandPool.get(); }
    const ::VkAllocationCallbacks*              getAllocator();


    void waitIdle() override { VK_CALL(vkDeviceWaitIdle(m_LogicalDevice)); }

    // IRender interface: isolated commands
    CommandBuffer* beginIsolateCommands(const std::string& context = "") override
    {
        VkCommandBuffer vkCmdBuf = VK_NULL_HANDLE;
        _graphicsCommandPool->allocateCommandBuffer(VK_COMMAND_BUFFER_LEVEL_PRIMARY, vkCmdBuf);
        const std::string debugName = "IsolatedCommandBuffer_" + context;
        setDebugObjectName(VK_OBJECT_TYPE_COMMAND_BUFFER, vkCmdBuf, debugName);
        setDebugObjectSummary(VK_OBJECT_TYPE_COMMAND_BUFFER,
                              vkCmdBuf,
                              std::format("isolated command buffer context='{}' queue=graphics oneTimeSubmit=true", context));
        // The facade owns the sink; the isolate caller records through the facade and the flush
        // happens in endIsolateCommands before the buffer is submitted.
        auto* cmdBuf = new CommandBuffer(std::make_unique<VulkanCommandSink>(this, vkCmdBuf));
        if (!cmdBuf->begin(true)) {
            delete cmdBuf;
            return nullptr;
        }
        return cmdBuf;
    }

    void endIsolateCommands(CommandBuffer* commandBuffer) override
    {
        if (!commandBuffer) {
            return;
        }
        auto vkCmdBuf = commandBuffer->getHandleAs<VkCommandBuffer>();

        // The flush is the visibility boundary: everything recorded into the facade lands here,
        // before the native buffer is closed and submitted.
        commandBuffer->end();
        getGraphicsQueues()[0].submit({vkCmdBuf});
        getGraphicsQueues()[0].waitIdle();
        vkFreeCommandBuffers(m_LogicalDevice, _graphicsCommandPool->_handle, 1, &vkCmdBuf);

        delete commandBuffer;
    }

    IDescriptorSetHelper* getDescriptorHelper() override;

  public:
    void allocateCommandBuffers(uint32_t size, std::vector<::VkCommandBuffer>& outCommandBuffers);


  private:

    /// Build the startup surface list (the surfaces the device must be able to
    /// present to) and the instance-level requirements they share.
    void initStartupSurfaces(const RenderCreateInfo& ci);
    void createInstance();
    void findPhysicalDevice();

    /// One VkSurfaceKHR per startup surface, before the device is picked: present
    /// support is what the queue plan is derived from.
    void createStartupSurfaceHandles();


    bool createLogicDevice(uint32_t graphicsQueueCount, uint32_t presentQueueCount);
    void initExtensionFunctions();
    bool createCommandPool();

    /// One signaled fence per flight slot. Signaled rather than not, so the
    /// first frame's wait passes without a "has any frame run yet" special case.
    bool createFrameFences();

    void createPipelineCache();
    void savePipelineCacheData();
    // void createDepthResources();

    bool isDeviceSuitable(const std::set<ya::DeviceFeature>& extensions,
                          const std::set<ya::DeviceFeature>& layers,
                          std::vector<const char*>&          extensionNames,
                          std::vector<const char*>&          layerNames);
    bool isInstanceSuitable(const std::set<ya::DeviceFeature>& extensions,
                            const std::set<ya::DeviceFeature>& layers,
                            std::vector<const char*>&          extensionNames,
                            std::vector<const char*>&          layerNames);


    bool isFeatureSupported(
        std::string_view                          contextStr,
        const std::vector<VkExtensionProperties>& availableExtensions,
        const std::vector<VkLayerProperties>&     availableLayers,
        const std::vector<ya::DeviceFeature>&     requestExtensions,
        const std::vector<ya::DeviceFeature>&     requestLayers,
        std::vector<const char*>&                 outExtensionNames,
        std::vector<const char*>&                 outLayerNames,
        bool                                      bDebug = false);

    /// Register one surface context per startup surface (swapchain + sync),
    /// after the device and its queues exist.
    bool createStartupSurfaces();
    void createFrameGpuTimingResources();
    void releaseFrameGpuTimingResources();
    void captureSelectedDeviceInfo();
    void updateCompletedFrameGpuTiming();
    void createPassGpuTimingResources();
    void releasePassGpuTimingResources();
    void updateCompletedPassGpuTiming();

    /// The frame's pass-timing window: opened by the first
    /// `beginPassGpuTimingQuery` after readback reset the bookkeeping, closed
    /// by the next readback.
    [[nodiscard]] VkQueryPool getPassGpuTimestampQueryPool() const { return _passGpuTimestampQueryPool; }

    /// Reserves a timestamp pair for `passName` and returns the query-pair base,
    /// or `kInvalidPassQueryIndex` when the frame's cap is exhausted (the pass
    /// then goes untimed; WARN fires once). The first bracket of a frame also
    /// resets the pool inside the given command buffer.
    uint32_t beginPassGpuTimingQuery(VkCommandBuffer commandBuffer, const char* passName);
};


} // namespace ya

#undef panic
