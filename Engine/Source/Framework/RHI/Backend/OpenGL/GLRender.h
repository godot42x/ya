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

#include "RHI/Core/RenderSurfaceContext.h"
#include "RHI/Core/Swapchain.h"
#include "RHI/Render.h"

#include <memory>
#include <unordered_map>

namespace ya
{

/// The window's default framebuffer, seen as a swapchain.
///
/// GL has no swapchain object: the default framebuffer IS the presentable
/// image, and the swap is the present. The two "images" are the front/back pair
/// the driver manages, so an image index buys nothing but a token the RHI's
/// acquire/present pair can carry.
class GLSwapchain final : public ISwapchain
{
  public:
    GLSwapchain(INativeWindow& window, const SwapchainCreateInfo& ci);

    void*                                      getHandle() const override { return nullptr; }
    Extent2D                                   getExtent() const override;
    EFormat::T                                 getFormat() const override { return EFormat::R8G8B8A8_UNORM; }
    uint32_t                                   getImageCount() const override { return 2; }
    uint32_t                                   getCurImageIndex() const override { return 0; }
    bool                                       recreate(const SwapchainCreateInfo& ci) override;
    bool                                       getVsync() const override { return _vsync; }
    void                                       setVsync(bool enabled) override { _vsync = enabled; }
    void                                       setPresentMode(EPresentMode::T presentMode) override { _presentMode = presentMode; }
    [[nodiscard]] EPresentMode::T              getPresentMode() const override { return _presentMode; }
    [[nodiscard]] std::vector<EPresentMode::T> getAvailablePresentModes() const override;

    [[nodiscard]] INativeWindow& window() const { return _window; }

  private:
    INativeWindow&  _window;
    bool            _vsync       = true;
    EPresentMode::T _presentMode = EPresentMode::FIFO;
};

class YA_RHI_BACKEND_API GLRenderSurfaceContext final : public IRenderSurfaceContext
{
  public:
    GLRenderSurfaceContext(GLRender& render, INativeWindow& window, const SwapchainCreateInfo& ci);
    ~GLRenderSurfaceContext() override = default;

    [[nodiscard]] INativeWindow* getNativeWindow() const override { return &_swapchain->window(); }
    [[nodiscard]] ISwapchain*    getSwapchain() const override { return _swapchain.get(); }
    bool                         buildPresentationImages(IRenderResourceFactory& factory, const char* labelPrefix,
                                                         std::vector<std::shared_ptr<RenderTexture>>& outImages) override;
    [[nodiscard]] bool           isPresentable() const override;
    void                         requestRecreate() override;
    bool                         begin(int32_t* imageIndex) override;
    [[nodiscard]] CommandBuffer* presentFallbackCommand(uint32_t imageIndex) override;
    bool                         present(int32_t imageIndex) override;
    void                         waitInFlight() override {}
    [[nodiscard]] void*          getCurrentImageAvailableSemaphore() override { return nullptr; }
    [[nodiscard]] void*          getRenderFinishedSemaphore() override { return nullptr; }

  private:
    GLRender&                    _render;
    std::unique_ptr<GLSwapchain> _swapchain;
};

/// The GL device: one context, one state, one sink.
struct YA_RHI_BACKEND_API GLRender final : public IRender
{
  public:
    GLRender() = default;
    ~GLRender() override;

    bool init(const RenderCreateInfo& ci) override;
    void destroy() override;

    void                                         setShaderStorage(std::shared_ptr<ShaderStorage> shaderStorage) override;
    [[nodiscard]] std::shared_ptr<ShaderStorage> getShaderStorage() override { return _shaderStorage; }

    void                   beginRecordedFrame() override;
    [[nodiscard]] uint64_t recordedFrameIndex() const override { return _frameIndex; }
    bool                   submitFrame(const std::vector<void*>& cmdBufs, const std::vector<void*>& waitSemaphores,
                                       const std::vector<void*>& signalSemaphores) override;

    [[nodiscard]] SurfaceId              createSurfaceContext(INativeWindow& window, const SwapchainCreateInfo& swapchainCI) override;
    [[nodiscard]] IRenderSurfaceContext* findSurface(SurfaceId id) const override;
    [[nodiscard]] IRenderSurfaceContext* findSurface(INativeWindow& window) const override;
    [[nodiscard]] SurfaceId              findSurfaceId(INativeWindow& window) const override;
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
    void                                    destroySemaphore(void* semaphore) override;
    void                                    submitToQueue(const std::vector<void*>& cmdBufs,
                                                          const std::vector<void*>& waitSemaphores,
                                                          const std::vector<void*>& signalSemaphores,
                                                          void*                     fence = nullptr) override;
    [[nodiscard]] const RenderCapabilities& getCapabilities() const override { return _capabilities; }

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

    [[nodiscard]] CommandBuffer* fallbackCommand() { return _fallbackCommand.get(); }

  private:
    OpenGLContext                                                         _context;
    GLState                                                               _state;
    std::unique_ptr<GLCommandSink>                                        _sink;
    std::unique_ptr<GLDescriptorHelper>                                   _descriptorHelper;
    std::unique_ptr<GLFrameBufferCache>                                   _frameBufferCache;
    std::unique_ptr<OpenGLRenderResourceFactory>                          _factory;
    std::shared_ptr<ShaderStorage>                                        _shaderStorage;
    std::unordered_map<uint32_t, std::unique_ptr<GLRenderSurfaceContext>> _surfaces;
    std::unique_ptr<CommandBuffer>                                        _fallbackCommand;
    RenderCapabilities                                                    _capabilities;
    uint32_t                                                              _nextSurfaceId = 1;
    uint64_t                                                              _frameIndex    = 0;
    bool                                                                  _initialized   = false;
};

} // namespace ya
