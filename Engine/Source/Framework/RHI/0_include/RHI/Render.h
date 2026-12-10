#pragma once

#include "Core/Base.h"
#include "RHI/RenderDefines.h"
#include "RHI/IndexedTextureSampling.h"
#include "RHI/Core/GpuMemoryStats.h"
#include "RHI/Core/MipGeneration.h"
#include "RHI/Core/RenderSurfaceContext.h"
#include "RHI/Core/SurfaceId.h"

#include <memory>
#include <string>
#include <unordered_map>

namespace ya
{

// Forward declarations
class CommandBuffer;
struct ISwapchain;
struct IDescriptorSetHelper;
struct IRenderResourceFactory;
struct RenderTargetSpec;
struct INativeWindow;
struct INativePresentationSurface;
struct ShaderStorage;


enum class ERenderObject : uint32_t
{
    DeviceMemory,
    Image,
    ImageView,
    DescriptorSet,
    // Add more as needed
};

struct RenderDeviceInfo
{
    std::string name;
    /// Driver identity as the API reports it (Vulkan: `driverName driverInfo`).
    std::string driver;
    std::string apiVersion;
};

struct TextureFormatSupportInfo
{
    bool sampled            = false;
    bool sampledTransferDst = false;
    bool linearSampled      = false;
};

struct RenderCapabilities
{
    /// The indexed-texture sampling budget and non-uniform-index support. The
    /// profile chosen from this is a program layout fact (capacity + encoding),
    /// so it must be read at pipeline creation, never on the draw path.
    indexed_texture::Capabilities indexedTextures;
    bool geometryShader      = false;
    bool computeShader       = false;
    bool storageBuffer       = false;
    /// Push constants are a device stage, not a hint: Vulkan has one in 1.0
    /// core, GL has none in any version this backend can meet. False means a
    /// pipeline layout that declares ranges cannot exist here -- the backend
    /// would drop them and the pass would record nothing.
    bool pushConstant        = false;
    bool drawIndirect             = false;
    bool drawIndexedIndirect      = false;
    bool drawIndexedIndirectCount = false;
    bool meshShader          = false;
    bool taskShader          = false;
    bool dynamicRendering    = false;
    bool portabilitySubset   = false;
    /// CULL_MODE as a dynamic state: core since Vulkan 1.3; on older devices
    /// requires the enabled VK_EXT_extended_dynamic_state extension. False
    /// means callers must bake the cull mode into the pipeline statically.
    bool dynamicCullMode     = false;
    /// An indexed draw may carry a non-zero base vertex (Vulkan's
    /// `vkCmdDrawIndexed` vertexOffset, GL's glDrawElementsBaseVertex). False is
    /// the answer of a backend that would ignore the offset -- which draws the
    /// wrong geometry rather than failing -- so a batcher that packs several
    /// batches into one vertex buffer folds the base into the indices it writes
    /// instead of passing it at the draw. The default is false because claiming
    /// it is a device fact.
    bool baseVertexDraw      = false;
    /// Which mip-generation modes this device can execute for at least one format, one bit per
    /// EMipGenerationMode (see mipGenerationModeBit). This is the device-wide summary a capability
    /// audit prints; the per-format answer is supportsMipGeneration(format, mode). A device that
    /// sets a bit here but cannot back it for its reference colour format warns at init.
    uint32_t mipGenerationModes = 0;
};

struct YA_RHI_API IRender : public plat_base<IRender>
{
    RenderCreateInfo _ci;
    ERenderAPI::T    _renderAPI = ERenderAPI::None;

    IRender() = default;
    virtual ~IRender() { YA_CORE_TRACE("IRender::~IRender()"); }

    // Delete copy operations
    IRender(const IRender&)            = delete;
    IRender& operator=(const IRender&) = delete;

    // Default move operations
    IRender(IRender&&)            = default;
    IRender& operator=(IRender&&) = default;

    static IRender* create(const RenderCreateInfo& ci);

    /// Whether this BUILD can hand back a device for `api`.
    ///
    /// The one authority for "is this backend compiled in": `create()` answers
    /// from it, and a caller that only wants to offer the choice (a settings
    /// row, a staged backend switch) asks it instead of re-deriving the answer
    /// from an enum allow-list that would drift from the factory. `None`,
    /// `DirectX12`, `Metal` and `ENUM_MAX` are not device backends and answer
    /// false.
    [[nodiscard]] static bool isRenderAPIAvailable(ERenderAPI::T api);
    /// Whether this build compiles the backend's sources at all. The difference it draws is the one
    /// a caller needs when c isRenderAPIAvailable answers no: "this configure has no such backend"
    /// and "the backend has no device yet" are two different things to go and fix.
    [[nodiscard]] static bool isRenderAPICompiledIn(ERenderAPI::T api);

    /// The backend a caller gets when it asks for nothing in particular.
    ///
    /// "Nothing in particular" used to mean Vulkan, which is a request: a compatible build then
    /// refuses to start because the default names a backend it does not carry. The default belongs
    /// to the build, and the order is stated once here -- Vulkan when it is compiled in, otherwise
    /// the compatible backend.
    [[nodiscard]] static ERenderAPI::T defaultRenderAPI();

    virtual bool init(const RenderCreateInfo& ci)
    {
        YA_CORE_TRACE("IRender::init()");
        _ci = ci;
        return true;
    }
    virtual void destroy() = 0;

    /// Shader compile/cache service consumed by the backend when building
    /// pipelines (created and injected by the render-runtime layer).
    virtual void                                 setShaderStorage(std::shared_ptr<ShaderStorage> shaderStorage) = 0;
    [[nodiscard]] virtual std::shared_ptr<ShaderStorage> getShaderStorage()                                   = 0;

    /// Frame-level bookkeeping for ONE recorded frame.
    ///
    /// The application calls this once per frame it records, after every
    /// presentation surface taking part in that frame has waited its own
    /// in-flight fences (`acquirePresentFrame` is where that wait happens) and
    /// before the frame is recorded. It reads back the previous frame's GPU
    /// timestamps, advances the frame generation, and flushes the deferred
    /// deletion queue for the resources the GPU can no longer be using.
    ///
    /// Deliberately NOT a surface property: no window is "the" window whose
    /// present advances the frame, so a frame that presents two windows
    /// advances the generation once, and a frame that presents none (every
    /// surface minimized, or no window) still retires what is safe.
    virtual void beginRecordedFrame() {}

    /// Monotonic generation of `beginRecordedFrame()`, starting at 0 for the
    /// first frame. Deferred retirement and any per-frame ring key off this
    /// number, never off a swapchain's image index.
    [[nodiscard]] virtual uint64_t recordedFrameIndex() const { return 0; }

    /// How many frames this device keeps in flight (see `kFramesInFlight`).
    /// Which slot of a per-frame ring a recording may use is bounded by this,
    /// not by any window.
    [[nodiscard]] virtual uint32_t framesInFlight() const { return kFramesInFlight; }

    /// Hand this frame's GPU work to the device: one or more command buffers,
    /// the semaphores to wait before running them (each presenting surface's
    /// acquired image) and the semaphores to signal when they are done (each
    /// presenting surface's render-finished). The device arms its own frame
    /// fence on the first call of a frame and signals it when all such work
    /// completes, so a frame may be submitted once or several times without any
    /// window owning "the" completion.
    ///
    /// A frame that submits nothing is legal and costs nothing: the slot's
    /// fence stays signaled, so the next frame's wait passes instead of hanging
    /// on a fence nobody was going to signal. That is what lets a frame record
    /// offscreen work, or skip recording entirely, without inventing a window to
    /// hang the frame's completion on.
    virtual bool submitFrame(const std::vector<void*>& cmdBufs,
                             const std::vector<void*>& waitSemaphores,
                             const std::vector<void*>& signalSemaphores)
    {
        (void)cmdBufs;
        (void)waitSemaphores;
        (void)signalSemaphores;
        return false;
    }

    /// Register one more presentable OS window on this device: creates that
    /// window's surface, swapchain and acquire/present sync, and returns the id
    /// that names it from now on. An invalid id means the window cannot be
    /// presented through the queue families this device enabled.
    ///
    /// The device enables the queues its `RenderCreateInfo::startupSurfaces`
    /// needed, so a window registered later is accepted exactly when it strips
    /// to one of those families; registering it may therefore fail on a device
    /// whose present support differs per window. That is a capability answer,
    /// not a rank: the device never privileges one of its surfaces, it only
    /// fixes its queue plan once.
    ///
    /// The device owns the surface from here on. Does not create a second
    /// backend. `destroySurfaceContext` it (or destroy the device) before
    /// destroying the native window.
    [[nodiscard]] virtual SurfaceId createSurfaceContext(INativePresentationSurface& window, const SwapchainCreateInfo& swapchainCI);

    /// The surface `id` names, or null when that id is stale (destroyed, or
    /// never registered on this device). Both the surface and the window are
    /// parameters because the renderer has no default window: a caller that
    /// owns a window names its own surface.
    [[nodiscard]] virtual IRenderSurfaceContext* findSurface(SurfaceId id) const
    {
        (void)id;
        return nullptr;
    }
    [[nodiscard]] virtual IRenderSurfaceContext* findSurface(INativePresentationSurface& window) const
    {
        (void)window;
        return nullptr;
    }

    /// The id this device registered `window` / `surface` under, or an invalid
    /// id when it owns no such surface. A caller that wants to file state per
    /// window (rather than per address) names its surface this way -- and so
    /// does a consumer holding only a pointer, which is how a surface-keyed
    /// cache stays keyed by identity rather than by address.
    [[nodiscard]] virtual SurfaceId findSurfaceId(INativePresentationSurface& window) const
    {
        (void)window;
        return {};
    }
    [[nodiscard]] virtual SurfaceId findSurfaceId(const IRenderSurfaceContext& surface) const
    {
        (void)surface;
        return {};
    }

    /// Release one surface: its swapchain images and sync are destroyed after
    /// its in-flight work completes, and ids handed out for it stop resolving.
    /// False when `id` is unknown or already released.
    virtual bool destroySurfaceContext(SurfaceId id)
    {
        (void)id;
        return false;
    }

    [[nodiscard]] ERenderAPI::T getAPI() const { return _renderAPI; }

    /// The device this backend selected, empty fields where the API has no
    /// such fact. A window/tooling/benchmark label: callers that only want to
    /// print which GPU is running should not have to downcast to a concrete
    /// backend to read its device info.
    [[nodiscard]] virtual RenderDeviceInfo getDeviceInfo() const { return {}; }

    /// The backend's native device object, opaque on purpose: a tool that needs
    /// it (RenderDoc capture) is not a reason for every renderer above the RHI to
    /// include a backend header and downcast. Null where the API has no single
    /// such handle.
    [[nodiscard]] virtual void* getNativeDeviceHandle() const { return nullptr; }

    /// Optional: give a backend object a name the graphics API's debug layer
    /// shows. `object` names the kind so the backend maps it to its own object
    /// type instead of every caller spelling one; a backend without such a
    /// concept ignores the call, which is why this has a default.
    virtual void setDebugObjectName(ERenderObject object, void* objectHandle, const char* name)
    {
        (void)object;
        (void)objectHandle;
        (void)name;
    }

    /// What this device's GPU memory looks like right now: bytes per resource
    /// class plus each memory heap's budget and usage. `bSupported` is false
    /// where the API has no such fact, which is the answer a caller shows as
    /// "n/a" -- not an empty breakdown.
    ///
    /// Cheap enough to call once a frame (the allocator keeps running totals
    /// and the heap budgets are a read), but not free: call it where the number
    /// is consumed, not on a hot path that ignores it.
    [[nodiscard]] virtual FGpuMemoryStats getGpuMemoryStats() const { return {}; }

    /**
     * @brief Allocate command buffers (returns generic CommandBuffer interface)
     */
    virtual void allocateCommandBuffers(uint32_t count, std::vector<std::shared_ptr<CommandBuffer>>& outBuffers) = 0;

    /**
     * @brief Wait for the device to become idle
     */
    virtual void waitIdle() = 0;

    struct RACommandBuffer
    {
        IRender*        _render;
        CommandBuffer* _cmdBuf;
        CommandBuffer* operator->() const { return _cmdBuf; }

        ~RACommandBuffer() { _render->endIsolateCommands(_cmdBuf); }
    };

    /**
     * @brief Begin recording commands for isolated/immediate execution
     * @return Command buffer for recording
     */
    virtual CommandBuffer* beginIsolateCommands(const std::string& context = "") = 0;

    /**
     * @brief End and submit isolated commands
     * @param commandBuffer The command buffer to submit
     */
    virtual void endIsolateCommands(CommandBuffer* commandBuffer) = 0;

    /**
     * @brief Get the descriptor set helper for updating descriptor sets
     * @return Pointer to descriptor set helper interface
     */
    virtual IDescriptorSetHelper* getDescriptorHelper() = 0;

    virtual IRenderResourceFactory* getResourceFactory() { return nullptr; }

    virtual TextureFormatSupportInfo queryTextureFormatSupport(EFormat::T format) const
    {
        (void)format;
        return {};
    }

    virtual bool isTextureFormatSupported(EFormat::T format, EImageUsage::T usage) const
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

    virtual bool isImageFormatSupported(EFormat::T format,
                                        EImageUsage::T usage,
                                        EImageCreateFlag::T flags = EImageCreateFlag::None,
                                        ESampleCount::T samples = ESampleCount::Sample_1) const
    {
        (void)format;
        (void)usage;
        (void)flags;
        (void)samples;
        return false;
    }

    virtual bool supportsMipGeneration(EFormat::T format) const
    {
        (void)format;
        return false;
    }

    /// Format + mode: the authority for "can this device generate mips of `format` using exactly
    /// `mode`". The default reads the capability bitmask and, for LinearBlit, the format-level query
    /// a backend already answers; a backend overrides only where it can do more. Undefined and modes
    /// the device does not implement answer false, so a caller can decide before recording.
    virtual bool supportsMipGeneration(EFormat::T format, EMipGenerationMode mode) const
    {
        if ((getCapabilities().mipGenerationModes & mipGenerationModeBit(mode)) == 0) {
            return false;
        }
        switch (mode)
        {
        case EMipGenerationMode::LinearBlit: return supportsMipGeneration(format);
        default:                             return false;
        }
    }

    virtual const RenderCapabilities& getCapabilities() const
    {
        static const RenderCapabilities caps{};
        return caps;
    }

    /**
     * Minimum offset alignment for dynamic uniform-buffer descriptors.
     *
     * Frame upload allocators use this value when several uniform slices share
     * one backing buffer. Backends must report their native limit; the default
     * keeps lightweight/mock render implementations valid until they opt in.
     */
    virtual uint32_t getUniformBufferOffsetAlignment() const { return 1; }

    virtual bool supportsGeometryShader() const { return getCapabilities().geometryShader; }
    virtual bool supportsPushConstants() const { return getCapabilities().pushConstant; }
    /// Whether a layout's push-constant ranges are still carried, without a push-constant stage --
    /// GL writes each member as a uniform value. Asked separately from \c supportsPushConstants
    /// because the two answer different things: the device fact is that this backend has no such
    /// stage, and this is what the recorder does instead. A backend that answers neither refuses
    /// the layout by name rather than dropping bytes.
    virtual bool emulatesPushConstants() const { return false; }
    virtual bool supportsMeshShader() const { return getCapabilities().meshShader; }
    virtual bool supportsComputeIndirect() const
    {
        const auto& caps = getCapabilities();
        return caps.computeShader && caps.storageBuffer && caps.drawIndirect;
    }

    /**
     * @brief Submit command buffers to graphics queue with synchronization
     * @param cmdBufs Command buffers to submit
     * @param waitSemaphores Semaphores to wait on before execution
     * @param signalSemaphores Semaphores to signal after execution
     * @param fence Optional fence to signal when complete
     */
    virtual void submitToQueue(
        const std::vector<void*>& cmdBufs,
        const std::vector<void*>& waitSemaphores,
        const std::vector<void*>& signalSemaphores,
        void*                     fence = nullptr) = 0;

    virtual void beginFrameGpuTiming(CommandBuffer* commandBuffer)
    {
        (void)commandBuffer;
    }

    virtual void endFrameGpuTiming(CommandBuffer* commandBuffer)
    {
        (void)commandBuffer;
    }

    virtual float getLastCompletedFrameGpuTimeMs() const
    {
        return 0.0f;
    }

    /// The last completed frame's per-pass GPU times keyed by pass name (the
    /// pass brackets the render graph recorded). Empty unless the backend
    /// supports pass timestamps and pass GPU timing produced a result. The
    /// reference is only valid until the next frame's readback.
    virtual void getCompletedPassGpuTimesMs(std::unordered_map<std::string, float>& outPassTimesMs) const
    {
        (void)outPassTimesMs;
    }

    /**
     * @brief Create a semaphore (for App-managed synchronization)
     * @param debugName Optional debug name for the semaphore
     * @return Opaque handle to semaphore
     */
    virtual void* createSemaphore(const char* debugName = nullptr) = 0;

    /**
     * @brief Destroy a semaphore created by createSemaphore
     * @param semaphore Semaphore to destroy
     */
    virtual void destroySemaphore(void* semaphore) = 0;

    /// A fence the app can wait on, the completion-tracking twin of
    /// createSemaphore: a caller that submits work it must observe finishing
    /// (an offscreen pass) names its own fence instead of downcasting to a
    /// backend to create one. Returns null where the backend cannot provide it,
    /// and the wait/destroy calls are then no-ops -- callers check the handle
    /// rather than assuming a synchronisation object exists.
    virtual void* createFence(const char* debugName = nullptr)
    {
        (void)debugName;
        return nullptr;
    }

    /// Wait until `fence` is signalled, then reset it for reuse. No-op on null.
    virtual void waitFence(void* fence) { (void)fence; }

    /// Destroy a fence created by createFence. No-op on null.
    virtual void destroyFence(void* fence) { (void)fence; }

    virtual void queueBeginLabel(const char* labelName, const float* colorRGBA = nullptr)
    {
        (void)labelName;
        (void)colorRGBA;
    }

    virtual void queueEndLabel() {}
};

} // namespace ya
