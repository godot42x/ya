#pragma once

#include "OpenGLContext.h"

#include "GLCommandSink.h"
#include "GLDescriptorSet.h"
#include "GLFrameBufferCache.h"
#include "GLShaderDialect.h"
#include "GLState.h"
// Complete on purpose: a unique_ptr member of an incomplete type only compiles
// while no TU instantiates its deleter, and a unity build picks that TU for us.
#include "OpenGLRenderResourceFactory.h"

#include "GLRenderSurfaceContext.h"

#include "RHI/Render.h"

#include <memory>
#include <unordered_map>

namespace ya
{

/// The GL device: one context, one state, one sink.
struct YA_RHI_GL_API GLRender final : public IRender
{
  public:
    GLRender() = default;
    ~GLRender() override;

    /// The backend's own census (see GLMemoryLedger): GL has no allocator to ask, so this is the
    /// sum of what the resources registered. Heaps stay empty -- the API reports no budget.
    [[nodiscard]] FGpuMemoryStats getGpuMemoryStats() const override;
    bool init(const RenderCreateInfo& ci) override;
    void destroy() override;

    void                                         setShaderStorage(std::shared_ptr<ShaderStorage> shaderStorage) override;
    [[nodiscard]] std::shared_ptr<ShaderStorage> getShaderStorage() override { return _shaderStorage; }

    void                   beginRecordedFrame() override;
    [[nodiscard]] uint64_t recordedFrameIndex() const override { return _frameIndex; }
    /// GL executes at record time: the store lands when the recorder closes and the swap is
    /// synchronous, so one frame is in flight. Returning the shared default would make a
    /// per-frame ring allocate slots that can never hold different work.
    [[nodiscard]] uint32_t framesInFlight() const override { return 1; }
    bool                   submitFrame(const std::vector<void*>& cmdBufs, const std::vector<void*>& waitSemaphores,
                                       const std::vector<void*>& signalSemaphores) override;

    [[nodiscard]] SurfaceId              createSurfaceContext(INativePresentationSurface& window, const SwapchainCreateInfo& swapchainCI) override;
    [[nodiscard]] IRenderSurfaceContext* findSurface(SurfaceId id) const override;
    [[nodiscard]] IRenderSurfaceContext* findSurface(INativePresentationSurface& window) const override;
    [[nodiscard]] SurfaceId              findSurfaceId(INativePresentationSurface& window) const override;
    [[nodiscard]] SurfaceId              findSurfaceId(const IRenderSurfaceContext& surface) const override;
    bool                                 destroySurfaceContext(SurfaceId id) override;

    [[nodiscard]] RenderDeviceInfo getDeviceInfo() const override { return _context.getDeviceInfo(); }
    [[nodiscard]] void*            getNativeDeviceHandle() const override { return _context.nativeContext(); }

    void                                    allocateCommandBuffers(uint32_t count, std::vector<std::shared_ptr<CommandBuffer>>& outBuffers) override;
    void                                    waitIdle() override;
    CommandBuffer*                          beginIsolateCommands(const std::string& context = "") override;
    void                                    endIsolateCommands(CommandBuffer* commandBuffer) override;
    IDescriptorSetHelper*                   getDescriptorHelper() override;
    IRenderResourceFactory*                 getResourceFactory() override;
    void*                                   createSemaphore(const char* debugName = nullptr) override;
    void*                                   createFence(const char* debugName = nullptr) override;
    void                                    waitFence(void* fence) override;
    void                                    destroyFence(void* fence) override;
    void                                    destroySemaphore(void* semaphore) override;
    void                                    submitToQueue(const std::vector<void*>& cmdBufs,
                                                          const std::vector<void*>& waitSemaphores,
                                                          const std::vector<void*>& signalSemaphores,
                                                          void*                     fence = nullptr) override;
    [[nodiscard]] const RenderCapabilities& getCapabilities() const override { return _capabilities; }

    /// The device has no push-constant stage (\c getCapabilities().pushConstant stays false); the
    /// sink writes the recorder's bytes as uniform values instead, so a layout's ranges are still
    /// honoured and must not be refused at creation.
    bool emulatesPushConstants() const override { return true; }

    /// What this backend can store and transfer per format, from the one table that
    /// maps a format to its GL triple. A format it cannot name answers false instead of
    /// silently getting a substitute.
    [[nodiscard]] TextureFormatSupportInfo queryTextureFormatSupport(EFormat::T format) const override;
    [[nodiscard]] bool isImageFormatSupported(EFormat::T format, EImageUsage::T usage,
                                              EImageCreateFlag::T flags = EImageCreateFlag::None,
                                              ESampleCount::T samples = ESampleCount::Sample_1) const override;
    /// Whether a filtered reduction is available for `format`: the LinearBlit path needs a
    /// colour format that glBlitFramebuffer can filter. Depth formats, compressed formats and
    /// integer external formats have no filtered reduction, so the answer is no and a caller
    /// states that instead of asking the driver to fail.
    using IRender::supportsMipGeneration;
    [[nodiscard]] bool supportsMipGeneration(EFormat::T format) const override;

    /// GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT: the device's answer, not a constant. Frame
    /// upload arenas slice one buffer and the slice stride has to satisfy it.
    [[nodiscard]] uint32_t getUniformBufferOffsetAlignment() const override { return _uniformBufferOffsetAlignment; }

    [[nodiscard]] OpenGLContext& context() { return _context; }
    [[nodiscard]] GLState&       state() { return _state; }
    [[nodiscard]] GLCommandSink& sink() { return *_sink; }
    /// The one descriptor table of this device. The pool allocates sets against it and
    /// the sink binds through it; there is no second path that binds a descriptor.
    [[nodiscard]] GLDescriptorHelper& descriptorHelper() { return *_descriptorHelper; }
    /// The one owner of texture -> framebuffer: a pass borrows a framebuffer from it
    /// instead of building one, and no sink keeps a cache of its own.
    [[nodiscard]] GLFrameBufferCache& frameBufferCache() { return *_frameBufferCache; }
    bool                         makeCurrent() { return _context.makeCurrent(); }

    /// The GLSL version this context accepts, as the number a source's #version
    /// line is compared against: GL 4.1 answers 410, GL 3.3 answers 330, a GLES
    /// 3.0 / WebGL2 context answers 300.
    ///
    /// A device fact, read from the context's own version string. Answering it at
    /// build time would describe the platform instead of the context that was
    /// actually created.
    [[nodiscard]] uint32_t glslVersion() const
    {
        if (_context.isEsContext()) {
            return 300;
        }
        return _context.versionMajor() * 100u + _context.versionMinor() * 10u;
    }

    /// Which GLSL family this context compiles (see gl::EGlslDialect).
    [[nodiscard]] gl::EGlslDialect glslDialect() const
    {
        return _context.isEsContext() ? gl::EGlslDialect::Es : gl::EGlslDialect::Desktop;
    }

  private:
    /// Fills _capabilities from the context's own version string. One pass over the API
    /// floors (compute/storage buffers are 4.3, geometry shaders 3.2, indirect draws 4.0)
    /// plus what this backend actually implements, because a capability a caller may read
    /// true has to be one the sink can record.
    void deriveCapabilities();

    OpenGLContext                                                         _context;
    GLState                                                               _state;
    std::unique_ptr<GLCommandSink>                                        _sink;
    std::unique_ptr<GLDescriptorHelper>                                   _descriptorHelper;
    std::unique_ptr<GLFrameBufferCache>                                   _frameBufferCache;
    std::unique_ptr<OpenGLRenderResourceFactory>                          _factory;
    std::shared_ptr<ShaderStorage>                                        _shaderStorage;
    std::unordered_map<uint32_t, std::unique_ptr<GLRenderSurfaceContext>> _surfaces;
    RenderCapabilities                                                    _capabilities;
    uint32_t                                                              _uniformBufferOffsetAlignment = 1;
    uint32_t                                                              _nextSurfaceId                = 1;
    uint64_t                                                              _frameIndex    = 0;
    bool                                                                  _initialized   = false;
};

} // namespace ya
