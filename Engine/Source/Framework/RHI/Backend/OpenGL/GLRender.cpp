#include "GLRender.h"

#include "RHI/NativeWindow.h"

#include "GLPipeline.h"
#include "OpenGLBuffer.h"
#include "OpenGLImage.h"
#include "OpenGLRenderResourceFactory.h"

#include "RHI/Core/CommandBuffer.h"
#include "RHI/Core/RenderTexture.h"

#include <Core/Log.h>

#include <algorithm>

namespace ya
{

GLSwapchain::GLSwapchain(INativeWindow& window, const SwapchainCreateInfo& ci) : _window(window)
{
    (void)ci;
}

Extent2D GLSwapchain::getExtent() const
{
    int width  = 0;
    int height = 0;
    const_cast<INativeWindow&>(_window).getDrawableSize(width, height);
    return Extent2D{.width  = static_cast<uint32_t>(std::max(width, 0)),
                    .height = static_cast<uint32_t>(std::max(height, 0))};
}

bool GLSwapchain::recreate(const SwapchainCreateInfo& ci)
{
    (void)ci;
    return true;
}

std::vector<EPresentMode::T> GLSwapchain::getAvailablePresentModes() const
{
    return {EPresentMode::FIFO};
}

GLRenderSurfaceContext::GLRenderSurfaceContext(GLRender& render, INativeWindow& window,
                                               const SwapchainCreateInfo& ci)
    : _render(render), _swapchain(std::make_unique<GLSwapchain>(window, ci))
{
}

bool GLRenderSurfaceContext::buildPresentationImages(IRenderResourceFactory& factory, const char* labelPrefix,
                                                     std::vector<std::shared_ptr<RenderTexture>>& outImages)
{
    (void)factory;
    (void)labelPrefix;
    (void)outImages;
    // GL has no image object for the window: the default framebuffer is the
    // presentable image, and it cannot be wrapped as a texture to be sampled or
    // attached. A pass that targets the window therefore renders into
    // framebuffer 0 (a RenderingInfo with no attachments), not into a
    // presentation image.
    YA_CORE_TRACE("GL surface: buildPresentationImages is not meaningful -- the default framebuffer is the image");
    return false;
}

bool GLRenderSurfaceContext::isPresentable() const
{
    int width  = 0;
    int height = 0;
    _swapchain->window().getDrawableSize(width, height);
    return width > 0 && height > 0 && !_swapchain->window().isMinimized();
}

void GLRenderSurfaceContext::requestRecreate() {}

bool GLRenderSurfaceContext::begin(int32_t* imageIndex)
{
    if (imageIndex == nullptr) {
        return false;
    }
    if (!isPresentable()) {
        *imageIndex = -1;
        return true;
    }
    *imageIndex = 0;
    return true;
}

CommandBuffer* GLRenderSurfaceContext::presentFallbackCommand(uint32_t imageIndex)
{
    (void)imageIndex;
    return _render.fallbackCommand();
}

bool GLRenderSurfaceContext::present(int32_t imageIndex)
{
    if (imageIndex < 0) {
        return true;
    }
    if (!_render.makeCurrent()) {
        return false;
    }
    return _render.context().swapBuffers();
}

GLRender::~GLRender()
{
    destroy();
}

bool GLRender::init(const RenderCreateInfo& ci)
{
    if (ci.startupSurfaces.empty() || ci.startupSurfaces.front().window == nullptr) {
        YA_CORE_ERROR("GL device: a startup window is required; GL has no headless context path here");
        return false;
    }
    if (!IRender::init(ci)) {
        return false;
    }

    INativeWindow& window = *ci.startupSurfaces.front().window;
    // Present is the swap; the swap interval follows the swapchain's vsync request.
    if (!_context.create(window, ci.startupSurfaces.front().swapchainCI.bVsync)) {
        YA_CORE_ERROR("GL device: could not create a GL context on the startup window");
        return false;
    }
    _state.invalidate();
    // The descriptor table and the framebuffer cache first: the sink reaches for both
    // from its first flush.
    _descriptorHelper  = std::make_unique<GLDescriptorHelper>(*this);
    _frameBufferCache  = std::make_unique<GLFrameBufferCache>(*this);
    _sink             = std::make_unique<GLCommandSink>(*this);
    _factory          = std::make_unique<OpenGLRenderResourceFactory>();
    _fallbackCommand = std::make_unique<CommandBuffer>(*_sink);
    _fallbackCommand->begin(false);
    _fallbackCommand->end();

    _capabilities.geometryShader      = true;
    _capabilities.computeShader       = false;
    _capabilities.storageBuffer       = false;
    _capabilities.drawIndirect        = true;
    _capabilities.drawIndexedIndirect = true;
    _capabilities.baseVertexDraw      = true;
    _capabilities.dynamicCullMode     = true;
    _capabilities.dynamicRendering    = true;

    for (const StartupSurfaceDesc& startup : ci.startupSurfaces) {
        if (startup.window != nullptr) {
            (void)createSurfaceContext(*startup.window, startup.swapchainCI);
        }
    }
    _initialized = true;
    YA_CORE_INFO("GL device up: {}", _context.getDeviceInfo().name);
    return true;
}

void GLRender::destroy()
{
    if (!_initialized && _sink == nullptr) {
        return;
    }
    _surfaces.clear();
    _fallbackCommand.reset();
    _sink.reset();
    // After the sink: nothing may bind through the table or borrow a framebuffer while its
    // user still exists.
    _descriptorHelper.reset();
    // Deleting the cached names needs a current context, which destroy() still has here.
    _frameBufferCache.reset();
    _factory.reset();
    _context.destroy();
    _initialized = false;
}

void GLRender::setShaderStorage(std::shared_ptr<ShaderStorage> shaderStorage)
{
    _shaderStorage = std::move(shaderStorage);
}

void GLRender::beginRecordedFrame()
{
    ++_frameIndex;
    makeCurrent();
}

bool GLRender::submitFrame(const std::vector<void*>& cmdBufs, const std::vector<void*>& waitSemaphores,
                           const std::vector<void*>& signalSemaphores)
{
    (void)cmdBufs;
    (void)waitSemaphores;
    (void)signalSemaphores;
    // The command path is immediate: CommandBuffer::end() already replayed the
    // stream into the context, so the submission only has to make it visible.
    glFlush();
    return true;
}

SurfaceId GLRender::createSurfaceContext(INativeWindow& window, const SwapchainCreateInfo& swapchainCI)
{
    if (_sink == nullptr) {
        return {};
    }
    const uint32_t index = _nextSurfaceId++;
    _surfaces.emplace(index, std::make_unique<GLRenderSurfaceContext>(*this, window, swapchainCI));
    return SurfaceId{.index = index, .generation = 1};
}

IRenderSurfaceContext* GLRender::findSurface(SurfaceId id) const
{
    if (!id.valid()) {
        return nullptr;
    }
    const auto it = _surfaces.find(id.index);
    return it == _surfaces.end() ? nullptr : it->second.get();
}

IRenderSurfaceContext* GLRender::findSurface(INativeWindow& window) const
{
    for (const auto& [index, surface] : _surfaces) {
        (void)index;
        if (surface->getNativeWindow() == &window) {
            return surface.get();
        }
    }
    return nullptr;
}

SurfaceId GLRender::findSurfaceId(INativeWindow& window) const
{
    for (const auto& [index, surface] : _surfaces) {
        if (surface->getNativeWindow() == &window) {
            return SurfaceId{.index = index, .generation = 1};
        }
    }
    return {};
}

SurfaceId GLRender::findSurfaceId(const IRenderSurfaceContext& surface) const
{
    for (const auto& [index, registered] : _surfaces) {
        if (registered.get() == &surface) {
            return SurfaceId{.index = index, .generation = 1};
        }
    }
    return {};
}

bool GLRender::destroySurfaceContext(SurfaceId id)
{
    if (!id.valid()) {
        return false;
    }
    return _surfaces.erase(id.index) > 0;
}

void GLRender::allocateCommandBuffers(uint32_t count, std::vector<std::shared_ptr<CommandBuffer>>& outBuffers)
{
    outBuffers.reserve(outBuffers.size() + count);
    for (uint32_t i = 0; i < count; ++i) {
        auto buffer = std::make_shared<CommandBuffer>(*_sink);
        buffer->begin(false);
        outBuffers.push_back(std::move(buffer));
    }
}

void GLRender::waitIdle()
{
    glFinish();
}

CommandBuffer* GLRender::beginIsolateCommands(const std::string& context)
{
    (void)context;
    auto* buffer = new CommandBuffer(*_sink);
    buffer->begin(false);
    return buffer;
}

void GLRender::endIsolateCommands(CommandBuffer* commandBuffer)
{
    if (commandBuffer == nullptr) {
        return;
    }
    commandBuffer->end();
    delete commandBuffer;
}

IDescriptorSetHelper* GLRender::getDescriptorHelper()
{
    // A real table, not a stub: a set written through this helper is what the sink binds
    // when a draw names it. It answers null only when the device is not initialized,
    // which is the same moment nothing else here can be called either.
    return _descriptorHelper.get();
}

IRenderResourceFactory* GLRender::getResourceFactory()
{
    return _factory.get();
}

void* GLRender::createSemaphore(const char* debugName)
{
    (void)debugName;
    // GL's present is the swap, which is synchronous with the driver's own
    // throttling; there is no semaphore object to hand out.
    return nullptr;
}

void GLRender::destroySemaphore(void* semaphore)
{
    (void)semaphore;
}

void GLRender::submitToQueue(const std::vector<void*>& cmdBufs, const std::vector<void*>& waitSemaphores,
                             const std::vector<void*>& signalSemaphores, void* fence)
{
    (void)cmdBufs;
    (void)waitSemaphores;
    (void)signalSemaphores;
    (void)fence;
    glFlush();
}

} // namespace ya
