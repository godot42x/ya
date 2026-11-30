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
    // A clear names its attachment; glClear would clear every draw buffer with the
    // last colour and has no way to leave one aspect of a depth/stencil view alone.
    GLboolean colorWrite[4] = {GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE};
    glGetBooleanv(GL_COLOR_WRITEMASK, colorWrite);
    GLboolean depthWrite = GL_TRUE;
    glGetBooleanv(GL_DEPTH_WRITEMASK, &depthWrite);
    GLint stencilWrite = 0;
    glGetIntegerv(GL_STENCIL_WRITEMASK, &stencilWrite);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glDepthMask(GL_TRUE);
    glStencilMask(0xFFu);

    const size_t attachments = std::min(clearValues.size(), _ci.attachments.size());
    for (size_t index = 0; index < attachments; ++index) {
        const EFormat::T  format = _ci.attachments[index].format;
        const ClearValue& clear  = clearValues[index];
        if (EFormat::isDepthFormat(format)) {
            const GLfloat depth = clear.isDepthStencil ? clear.depthStencil.depth : 1.0f;
            const GLint   stencil = clear.isDepthStencil ? static_cast<GLint>(clear.depthStencil.stencil) : 0;
            if (EFormat::isDepthStencilFormat(format)) {
                glClearBufferfi(GL_DEPTH_STENCIL, 0, depth, stencil);
            }
            else {
                glClearBufferfv(GL_DEPTH, 0, &depth);
            }
            continue;
        }
        const GLfloat value[4] = {clear.color.r, clear.color.g, clear.color.b, clear.color.a};
        if (format == EFormat::R32_UINT) {
            const GLuint integerValue[4] = {static_cast<GLuint>(value[0]), static_cast<GLuint>(value[1]),
                                            static_cast<GLuint>(value[2]), static_cast<GLuint>(value[3])};
            glClearBufferuiv(GL_COLOR, static_cast<GLint>(index), integerValue);
        }
        else {
            glClearBufferfv(GL_COLOR, static_cast<GLint>(index), value);
        }
    }

    glColorMask(colorWrite[0], colorWrite[1], colorWrite[2], colorWrite[3]);
    glDepthMask(depthWrite);
    glStencilMask(static_cast<GLuint>(stencilWrite));
}

} // namespace ya
