#include "GLRenderSurfaceContext.h"

#include "GLRender.h"

#include "GLFrameBuffer.h"
#include "RHI/Core/CommandBuffer.h"
#include "RHI/Core/FrameBuffer.h"
#include "RHI/Core/ImageResource.h"
#include "RHI/Core/RenderResourceFactory.h"
// The constructor takes the window by its RHI type and binds the seam base from it, so
// the derivation has to be complete here.
#include "RHI/NativeWindow.h"

#include "Core/Log.h"

#include "GLProc.h"

#include <format>

namespace ya
{

namespace
{

/// GL's default framebuffer cannot be sampled or attached to the display graph. The
/// composer therefore writes one ordinary image, and this is the one seam that copies
/// it to the drawable: a same-size, same-format blit, with the FBO borrowed from the
/// device cache. The state cache is synced through GLFrameBuffer so no later pass sees
/// a framebuffer it did not bind.
void blitPresentationImage(GLRender& render, const std::shared_ptr<ImageResource>& resource)
{
    if (!resource || !resource->isValid()) {
        return;
    }
    FrameBufferCreateInfo ci;
    ci.label  = "GL presentation read";
    ci.width  = resource->getWidth();
    ci.height = resource->getHeight();
    ci.colorImages.push_back(resource->getImageShared());

    auto* framebuffer = render.frameBufferCache().acquire(ci);
    if (framebuffer == nullptr || !framebuffer->begin(nullptr)) {
        return;
    }
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    glReadBuffer(GL_COLOR_ATTACHMENT0);
    glBlitFramebuffer(0, 0, static_cast<GLint>(ci.width), static_cast<GLint>(ci.height),
                      0, 0, static_cast<GLint>(ci.width), static_cast<GLint>(ci.height),
                      GL_COLOR_BUFFER_BIT, GL_NEAREST);
    framebuffer->end(nullptr);
}

} // namespace

GLRenderSurfaceContext::GLRenderSurfaceContext(GLRender& render, INativePresentationSurface& window,
                                               const SwapchainCreateInfo& ci)
    : _render(render), _surface(window), _swapchain(window, ci)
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
    _lastExtent      = _swapchain.getExtent();
    _lastPresentMode = _swapchain.getPresentMode();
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
    outImages.clear();
    _presentationImages.clear();

    const Extent2D extent = _swapchain.getExtent();
    if (extent.width == 0 || extent.height == 0) {
        return false;
    }

    const char* prefix = labelPrefix ? labelPrefix : "Presentation";
    auto image = createImageResource(
        factory,
        ImageResourceCreateInfo{
            .label     = std::format("{}_Presentation", prefix),
            .width     = extent.width,
            .height    = extent.height,
            .format    = _swapchain.getFormat(),
            .usage     = static_cast<EImageUsage::T>(EImageUsage::ColorAttachment | EImageUsage::Sampled |
                                                     EImageUsage::TransferSrc),
            .layerCount = 1,
            .mipLevels  = 1,
        });
    if (!image) {
        return false;
    }

    outImages.push_back(std::move(image));
    _presentationImages = outImages;
    return true;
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
    const Extent2D        extent      = _swapchain.getExtent();
    const EPresentMode::T presentMode = _swapchain.getPresentMode();
    if (extent.width != _lastExtent.width || extent.height != _lastExtent.height ||
        presentMode != _lastPresentMode) {
        const ISwapchain::DiffInfo oldState{.extent = _lastExtent, .presentMode = _lastPresentMode};
        const ISwapchain::DiffInfo newState{.extent = extent, .presentMode = presentMode};
        _lastExtent      = extent;
        _lastPresentMode = presentMode;
        _swapchain.onRecreate.broadcast(oldState, newState, true);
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

FPresentResult GLRenderSurfaceContext::present(int32_t imageIndex)
{
    if (imageIndex < 0) {
        return FPresentResult::NotAttemptedResult("the surface had no acquisition for this frame");
    }
    if (!_render.makeCurrent()) {
        return FPresentResult::Native(EPresentOutcome::Failed, 0,
                                      "the device could not make this surface's context current");
    }
    if (!_presentationImages.empty()) {
        blitPresentationImage(_render, _presentationImages.front());
    }
    if (!_render.context().swapBuffers()) {
        return FPresentResult::Native(EPresentOutcome::Failed, 0, "the platform swap failed");
    }
    return FPresentResult::PresentedResult();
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
