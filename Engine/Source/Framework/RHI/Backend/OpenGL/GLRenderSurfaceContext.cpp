#include "GLRenderSurfaceContext.h"

#include "GLRender.h"

#include "RHI/Core/CommandBuffer.h"
#include "RHI/Core/ImageResource.h"
// The constructor takes the window by its RHI type and binds the seam base from it, so
// the derivation has to be complete here.
#include "RHI/NativeWindow.h"

#include "Core/Log.h"

#include "glad/glad.h"

namespace ya
{

GLRenderSurfaceContext::GLRenderSurfaceContext(GLRender& render, INativeWindow& window,
                                               const SwapchainCreateInfo& ci)
    : _render(render), _surface(window), _window(&window), _swapchain(window, ci)
{
}

GLRenderSurfaceContext::~GLRenderSurfaceContext()
{
    // The recording wraps the device's sink and owns no GL object, so releasing it here
    // is safe in either destruction order; it must not outlive this surface's reference
    // to the device.
    _presentCommand.reset();
}

bool GLRenderSurfaceContext::init(const SwapchainCreateInfo& ci)
{
    _swapchain.recreate(ci);
    if (!_render.makeCurrent()) {
        YA_CORE_ERROR("GL surface: no current context to apply the swap interval on");
        return false;
    }
    // A driver that refuses the interval still presents; the refusal is reported by the
    // context, and reporting it here as a surface failure would be a lie about the window.
    (void)_render.context().setSwapInterval(_swapchain.getVsync());
    return true;
}

bool GLRenderSurfaceContext::buildPresentationImages(IRenderResourceFactory& factory, const char* labelPrefix,
                                                     std::vector<std::shared_ptr<ImageResource>>& outImages)
{
    (void)factory;
    (void)labelPrefix;
    (void)outImages;
    // GL has no image object for the window: the default framebuffer is the presentable
    // image and it cannot be wrapped as a texture to be sampled or attached. A pass that
    // targets the window therefore renders into framebuffer 0 (a RenderingInfo with no
    // attachments), not into a presentation image.
    YA_CORE_TRACE("GL surface: buildPresentationImages is not meaningful -- the default framebuffer is the image");
    return false;
}

bool GLRenderSurfaceContext::isPresentable() const
{
    if (!_surface.isPresentable()) {
        return false;
    }
    const Extent2D extent = _swapchain.getExtent();
    return extent.width > 0 && extent.height > 0;
}

void GLRenderSurfaceContext::requestRecreate()
{
    // Nothing is rebuilt: the drawable belongs to the surface and the images are the
    // driver's. What a recreate can change is the interval, and the next begin applies it.
    _bRecreate = true;
}

bool GLRenderSurfaceContext::begin(int32_t* imageIndex)
{
    if (imageIndex == nullptr) {
        return false;
    }
    if (_bRecreate) {
        _bRecreate = false;
        if (_render.makeCurrent()) {
            (void)_render.context().setSwapInterval(_swapchain.getVsync());
        }
    }
    if (!isPresentable()) {
        *imageIndex = -1;
        return true;
    }
    if (!_render.makeCurrent()) {
        return false;
    }
    // The default framebuffer has no acquire: the driver's back buffer IS the image, and
    // its index is the constant this backend presents.
    *imageIndex = 0;
    return true;
}

CommandBuffer* GLRenderSurfaceContext::presentFallbackCommand(uint32_t imageIndex)
{
    (void)imageIndex;
    if (!_render.makeCurrent()) {
        return nullptr;
    }
    if (_presentCommand == nullptr) {
        _presentCommand = std::make_unique<CommandBuffer>(_render.sink());
    }
    // A frame that acquired an image and recorded nothing still has to hand the frame
    // submission a command buffer (FFrameSubmission legalizes such an image through this
    // recording). GL transitions no layout, so the recording is empty -- but it is a real
    // recording of this device's one command path, re-begun so a previous empty pass is
    // not replayed, and the frame's own submission still carries it.
    _presentCommand->begin(false);
    (void)_presentCommand->end();
    return _presentCommand.get();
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

void GLRenderSurfaceContext::waitInFlight()
{
    // GL presents synchronously and has no per-surface fence: the swap already ordered
    // this window's work. Finishing the context is the honest answer to "the last image
    // is no longer in use".
    if (_render.makeCurrent()) {
        glFinish();
    }
}

} // namespace ya
