#include "GLRenderPass.h"

#include "GLFrameBuffer.h"
#include "GLRender.h"

#include <algorithm>

namespace ya
{

GLRenderPass::GLRenderPass(GLRender& render) : _render(render) {}

bool GLRenderPass::recreate(const RenderPassCreateInfo& ci)
{
    // A GL pass owns no object to build: what it needs from the create info is
    // which attachments exist, so a clear list can be matched to them. Stored in
    // the interface's own member, which getAttachmentDesc() already reads.
    _ci = ci;
    return true;
}

void GLRenderPass::begin(CommandBuffer* commandBuffer, IFrameBuffer* framebuffer, const Extent2D& extent,
                         const std::vector<ClearValue>& clearValues)
{
    (void)commandBuffer;
    _currentFramebuffer = framebuffer != nullptr
                            ? static_cast<GLuint>(reinterpret_cast<uintptr_t>(framebuffer->getHandle()))
                            : 0;

    _render.state().useFramebuffer(_currentFramebuffer);
    _render.state().setViewport(0.0f, 0.0f, static_cast<float>(extent.width), static_cast<float>(extent.height));

    clearAttachments(clearValues);
}

void GLRenderPass::end(CommandBuffer* commandBuffer)
{
    (void)commandBuffer;
    _render.state().useFramebuffer(0);
    _currentFramebuffer = 0;
}

EFormat::T GLRenderPass::getDepthFormat() const
{
    for (const AttachmentDescription& attachment : _ci.attachments) {
        if (EFormat::isDepthFormat(attachment.format)) {
            return attachment.format;
        }
    }
    return EFormat::Undefined;
}

void GLRenderPass::clearAttachments(const std::vector<ClearValue>& clearValues)
{
    // The attachment's FORMAT decides which clear a slot takes, because it is what
    // the attachment point actually is; the clear value is positional and carries
    // no type of its own that GL would check.
    GLbitfield clearMask = 0;

    const size_t attachments = std::min(clearValues.size(), _ci.attachments.size());
    for (size_t index = 0; index < attachments; ++index) {
        const EFormat::T  format = _ci.attachments[index].format;
        const ClearValue& clear  = clearValues[index];

        if (EFormat::isDepthFormat(format)) {
            clearMask |= GL_DEPTH_BUFFER_BIT;
            // glClearDepth is the 3.3-core spelling; glClearDepthf is 4.1/ES only.
            glClearDepth(static_cast<GLdouble>(clear.depthStencil.depth));
            if (EFormat::isDepthStencilFormat(format)) {
                clearMask |= GL_STENCIL_BUFFER_BIT;
                glClearStencil(static_cast<GLint>(clear.depthStencil.stencil));
            }
        }
        else {
            clearMask |= GL_COLOR_BUFFER_BIT;
            glClearColor(clear.color.r, clear.color.g, clear.color.b, clear.color.a);
        }
    }

    if (clearMask != 0) {
        glClear(clearMask);
    }
}

} // namespace ya
