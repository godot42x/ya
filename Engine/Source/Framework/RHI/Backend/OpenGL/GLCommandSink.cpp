#include "GLCommandSink.h"

#include "GLPipeline.h"
#include "GLRender.h"
#include "GLUnimplemented.h"
#include "OpenGLBuffer.h"
#include "OpenGLImage.h"
#include "OpenGLRenderResourceFactory.h"

#include <Core/Log.h>

#include <algorithm>

namespace ya
{

namespace
{

bool attributeFormat(EVertexAttributeFormat::T format, GLint& components, GLenum& type, bool& normalized)
{
    normalized = false;
    switch (format) {
    case EVertexAttributeFormat::Float32:
        components = 1;
        type       = GL_FLOAT;
        return true;
    case EVertexAttributeFormat::Float32x2:
        components = 2;
        type       = GL_FLOAT;
        return true;
    case EVertexAttributeFormat::Float32x3:
        components = 3;
        type       = GL_FLOAT;
        return true;
    case EVertexAttributeFormat::Float32x4:
        components = 4;
        type       = GL_FLOAT;
        return true;
    case EVertexAttributeFormat::Int32:
        components = 1;
        type       = GL_INT;
        return true;
    case EVertexAttributeFormat::Int32x2:
        components = 2;
        type       = GL_INT;
        return true;
    case EVertexAttributeFormat::Int32x3:
        components = 3;
        type       = GL_INT;
        return true;
    case EVertexAttributeFormat::Int32x4:
        components = 4;
        type       = GL_INT;
        return true;
    case EVertexAttributeFormat::Uint32:
        components = 1;
        type       = GL_UNSIGNED_INT;
        return true;
    case EVertexAttributeFormat::Uint32x2:
        components = 2;
        type       = GL_UNSIGNED_INT;
        return true;
    case EVertexAttributeFormat::Uint32x3:
        components = 3;
        type       = GL_UNSIGNED_INT;
        return true;
    case EVertexAttributeFormat::Uint32x4:
        components = 4;
        type       = GL_UNSIGNED_INT;
        return true;
    default: return false;
    }
}

GLenum primitiveOf(EPrimitiveType::T primitive)
{
    switch (primitive) {
    case EPrimitiveType::Line:         return GL_LINES;
    case EPrimitiveType::TriangleList: return GL_TRIANGLES;
    default:                           return GL_TRIANGLES;
    }
}

} // namespace

GLCommandSink::GLCommandSink(GLRender& render) : _render(render), _state(render.state()) {}

void GLCommandSink::execute(const CommandStream& stream)
{
    _render.makeCurrent();
    replayCommands(*this, stream);
}

void GLCommandSink::flush()
{
    glFlush();
}

CommandBufferHandle GLCommandSink::getHandle() const
{
    return CommandBufferHandle(static_cast<void*>(const_cast<GLCommandSink*>(this)));
}

bool GLCommandSink::begin(bool oneTimeSubmit)
{
    (void)oneTimeSubmit;
    if (!_render.makeCurrent()) {
        return false;
    }
    _state.invalidate();
    _pipeline        = nullptr;
    _layoutDirty     = true;
    _passFramebuffer = nullptr;
    return true;
}

bool GLCommandSink::end()
{
    glFlush();
    return true;
}

void GLCommandSink::reset()
{
    _pipeline        = nullptr;
    _layoutDirty     = true;
    _passFramebuffer = nullptr;
}

bool GLCommandSink::generateMipmaps(IImage* image, EImageLayout::T baseLevelLayout, EImageLayout::T finalLayout)
{
    (void)baseLevelLayout;
    (void)finalLayout;
    auto* glImage = static_cast<OpenGLImage*>(image);
    if (glImage == nullptr || glImage->glHandle() == 0) {
        return false;
    }
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(glImage->glTarget(), glImage->glHandle());
    glGenerateMipmap(glImage->glTarget());
    return true;
}

void GLCommandSink::reportUnsupported(const char* what)
{
    // One mechanism for "this entry point does nothing yet", so the GL backend
    // names each gap once per process regardless of which layer noticed it.
    gl::reportUnimplemented(what);
}

void GLCommandSink::applyBindPipeline(IGraphicsPipeline* pipeline)
{
    _pipeline = static_cast<GLGraphicsPipeline*>(pipeline);
    if (_pipeline == nullptr) {
        _state.useProgram(0);
        return;
    }
    // The pipeline applies its own fixed-function state: the descriptor belongs to it,
    // and GL has no state object that could apply it later. The sink only has to know
    // which pipeline is current and that the vertex layout belongs to it.
    _pipeline->bind(getHandle());
    _layoutDirty = true;
}

void GLCommandSink::applyBindComputePipeline(IComputePipeline* pipeline)
{
    (void)pipeline;
    reportUnsupported("compute pipeline");
}

void GLCommandSink::applyBindVertexBuffer(uint32_t binding, const IBuffer* buffer, uint64_t offset)
{
    const auto* glBuffer = static_cast<const OpenGLBuffer*>(buffer);
    _state.useVertexBuffer(binding, glBuffer != nullptr ? glBuffer->glHandle() : 0, offset);
    _layoutDirty = true;
}

void GLCommandSink::applyBindIndexBuffer(IBuffer* buffer, uint64_t offset, bool use16BitIndices)
{
    const auto* glBuffer = static_cast<const OpenGLBuffer*>(buffer);
    _state.useIndexBuffer(glBuffer != nullptr ? glBuffer->glHandle() : 0, offset, use16BitIndices);
    // The element buffer binding is vertex-array state in GL, so it is set when
    // the layout is applied (see ensureVertexLayout).
    _layoutDirty = true;
}

void GLCommandSink::ensureVertexLayout()
{
    if (!_layoutDirty || _pipeline == nullptr) {
        return;
    }
    _state.useVertexArray(_pipeline->vertexArray());

    const GraphicsPipelineCreateInfo& ci = _pipeline->getDesc();
    for (const VertexAttribute& attribute : ci.shaderDesc.vertexAttributes) {
        GLint  components = 0;
        GLenum type       = GL_FLOAT;
        bool   normalized = false;
        if (!attributeFormat(attribute.format, components, type, normalized)) {
            reportUnsupported("vertex format");
            continue;
        }
        const GLState::VertexSlot& slot   = _state.vertexSlot(attribute.bufferSlot);
        uint32_t                   stride = 0;
        for (const VertexBufferDescription& desc : ci.shaderDesc.vertexBufferDescs) {
            if (desc.slot == attribute.bufferSlot) {
                stride = desc.pitch;
                break;
            }
        }
        glBindBuffer(GL_ARRAY_BUFFER, slot.buffer);
        glEnableVertexAttribArray(static_cast<GLuint>(attribute.location));
        glVertexAttribPointer(static_cast<GLuint>(attribute.location), components, type, normalized ? GL_TRUE : GL_FALSE, static_cast<GLsizei>(stride), reinterpret_cast<const void*>(static_cast<uintptr_t>(slot.offset + attribute.offset)));
    }
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, _state.indexBuffer());
    _layoutDirty = false;
}

void GLCommandSink::applyDraw(uint32_t vertexCount, uint32_t instanceCount, uint32_t firstVertex,
                              uint32_t firstInstance)
{
    if (_pipeline == nullptr) {
        return;
    }
    ensureVertexLayout();
    const GLenum mode = primitiveOf(_pipeline->getDesc().primitiveType);
    if (firstInstance != 0) {
        reportUnsupported("instance draw");
        return;
    }
    if (instanceCount <= 1) {
        glDrawArrays(mode, static_cast<GLint>(firstVertex), static_cast<GLsizei>(vertexCount));
    }
    else {
        glDrawArraysInstanced(mode, static_cast<GLint>(firstVertex), static_cast<GLsizei>(vertexCount), static_cast<GLsizei>(instanceCount));
    }
}

void GLCommandSink::applyDrawIndexed(uint32_t indexCount, uint32_t instanceCount, uint32_t firstIndex,
                                     int32_t vertexOffset, uint32_t firstInstance)
{
    if (_pipeline == nullptr) {
        return;
    }
    ensureVertexLayout();
    const GLenum   mode       = primitiveOf(_pipeline->getDesc().primitiveType);
    const GLenum   indexType  = _state.indexUses16Bit() ? GL_UNSIGNED_SHORT : GL_UNSIGNED_INT;
    const uint64_t indexBytes = _state.indexUses16Bit() ? 2 : 4;
    const auto*    offset =
        reinterpret_cast<const void*>(static_cast<uintptr_t>(_state.indexOffset() + indexBytes * firstIndex));
    if (firstInstance != 0) {
        reportUnsupported("instance draw");
        return;
    }
    if (instanceCount <= 1) {
        glDrawElementsBaseVertex(mode, static_cast<GLsizei>(indexCount), indexType, offset, vertexOffset);
    }
    else {
        glDrawElementsInstancedBaseVertex(mode, static_cast<GLsizei>(indexCount), indexType, offset, static_cast<GLsizei>(instanceCount), vertexOffset);
    }
}

void GLCommandSink::applyDrawIndirect(IBuffer*, uint64_t, uint32_t, uint32_t) { reportUnsupported("indirect draw"); }
void GLCommandSink::applyDrawIndexedIndirect(IBuffer*, uint64_t, uint32_t, uint32_t)
{
    reportUnsupported("indirect draw");
}
void GLCommandSink::applyDrawIndexedIndirectCount(const CommandIndirectCount&) { reportUnsupported("indirect draw"); }

void GLCommandSink::applySetViewport(float x, float y, float width, float height, float minDepth, float maxDepth)
{
    (void)minDepth;
    (void)maxDepth;
    _state.setViewport(x, y, width, height);
}

void GLCommandSink::applySetScissor(int32_t x, int32_t y, uint32_t width, uint32_t height)
{
    _state.setScissorEnabled(width != 0 && height != 0);
    _state.setScissor(x, y, width, height);
}

void GLCommandSink::applySetCullMode(ECullMode::T cullMode)
{
    switch (cullMode) {
    case ECullMode::None: glDisable(GL_CULL_FACE); break;
    case ECullMode::Front:
        glEnable(GL_CULL_FACE);
        glCullFace(GL_FRONT);
        break;
    case ECullMode::Back:
        glEnable(GL_CULL_FACE);
        glCullFace(GL_BACK);
        break;
    case ECullMode::FrontAndBack:
        glEnable(GL_CULL_FACE);
        glCullFace(GL_FRONT_AND_BACK);
        break;
    }
}

void GLCommandSink::applySetPolygonMode(EPolygonMode::T polygonMode)
{
    switch (polygonMode) {
    case EPolygonMode::Fill:  glPolygonMode(GL_FRONT_AND_BACK, GL_FILL); break;
    case EPolygonMode::Line:  glPolygonMode(GL_FRONT_AND_BACK, GL_LINE); break;
    case EPolygonMode::Point: glPolygonMode(GL_FRONT_AND_BACK, GL_POINT); break;
    }
}

void GLCommandSink::applySetDepthBias(float constantFactor, float clamp, float slopeFactor)
{
    if (constantFactor == 0.0f && clamp == 0.0f && slopeFactor == 0.0f) {
        glDisable(GL_POLYGON_OFFSET_FILL);
        return;
    }
    glEnable(GL_POLYGON_OFFSET_FILL);
    glPolygonOffset(slopeFactor, constantFactor);
    (void)clamp;
}

void GLCommandSink::applyPushConstants(IPipelineLayout*, EShaderStage::T, uint32_t, uint32_t, const void*)
{
    reportUnsupported("push constants");
}

void GLCommandSink::applyDebugBeginLabel(const char*, const float*) {}
void GLCommandSink::applyDebugEndLabel() {}
void GLCommandSink::applyBeginGpuPass(const char*) {}
void GLCommandSink::applyEndGpuPass() {}

void GLCommandSink::applyBeginRendering(const RenderingInfo& info)
{
    const float width  = std::max(info.attachments.renderArea.extent.x, 0.0f);
    const float height = std::max(info.attachments.renderArea.extent.y, 0.0f);

    // The pass's attachments ARE a framebuffer, so they become one: GLFrameBuffer is
    // the only object in this backend that creates FBOs. The device used to keep a
    // texture -> FBO table of its own, which made the attachment mapping exist twice;
    // it is gone, and the mapping lives in that object.
    FrameBufferCreateInfo createInfo;
    createInfo.label  = "GL dynamic rendering";
    createInfo.width  = static_cast<uint32_t>(width);
    createInfo.height = static_cast<uint32_t>(height);
    for (const RenderAttachment& attachment : info.attachments.colors) {
        auto* view = dynamic_cast<OpenGLImageView*>(attachment.imageView);
        if (view != nullptr && view->imageShared()) {
            createInfo.colorImages.push_back(view->imageShared());
        }
    }
    if (info.attachments.depth.has_value()) {
        if (auto* depthView = dynamic_cast<OpenGLImageView*>(info.attachments.depth->imageView); depthView != nullptr) {
            createInfo.depthImages = depthView->imageShared();
        }
    }

    _passFramebuffer = std::make_unique<GLFrameBuffer>(_render);
    if (!_passFramebuffer->recreate(createInfo) || !_passFramebuffer->begin(nullptr)) {
        // The framebuffer already named why (an incomplete FBO logs its status).
        // Binding nothing is better than writing into whatever was bound last.
        _state.useFramebuffer(0);
    }

    if (width != 0.0f && height != 0.0f) {
        _state.setViewport(0.0f, 0.0f, width, height);
        _state.setScissorEnabled(false);
    }

    for (const RenderAttachment& attachment : info.attachments.colors) {
        if (attachment.loadOp == EAttachmentLoadOp::Clear) {
            const ClearColorValue& clear = attachment.clearValue.color;
            glClearColor(clear.r, clear.g, clear.b, clear.a);
            glClear(GL_COLOR_BUFFER_BIT);
        }
    }
    if (info.attachments.depth.has_value() && info.attachments.depth->loadOp == EAttachmentLoadOp::Clear) {
        glClearDepth(static_cast<GLdouble>(info.attachments.depth->clearValue.depthStencil.depth));
        glClear(GL_DEPTH_BUFFER_BIT);
    }
}

void GLCommandSink::applyEndRendering(const RenderingInfo& info)
{
    (void)info;
    if (_passFramebuffer != nullptr) {
        _passFramebuffer->end(nullptr);
        _passFramebuffer.reset();
    }
    _state.useFramebuffer(0);
}

void GLCommandSink::applyBindDescriptorSets(const CommandDescriptorBinding&) { reportUnsupported("descriptor sets"); }
void GLCommandSink::applyDispatch(uint32_t, uint32_t, uint32_t) { reportUnsupported("dispatch"); }
void GLCommandSink::applyDispatchIndirect(IBuffer*, uint64_t) { reportUnsupported("dispatch"); }
void GLCommandSink::applyCopyBuffer(const CommandBufferCopy&) { reportUnsupported("copy"); }
void GLCommandSink::applyCopyImage(const CommandImageCopy&) { reportUnsupported("copy"); }
void GLCommandSink::applyCopyBufferToImage(const CommandBufferImageCopy&) { reportUnsupported("copy"); }
void GLCommandSink::applyCopyImageToBuffer(const CommandImageBufferCopy&) { reportUnsupported("copy"); }

void GLCommandSink::applyTransitionImageLayout(const CommandImageTransition&)
{
    // GL has no layout: the driver orders reads and writes of the same object.
    // Nothing to record, and nothing is lost -- but it is also not a barrier, so
    // a future async copy path must not assume otherwise.
}

void GLCommandSink::applyFillBuffer(const CommandFillBuffer&) { reportUnsupported("fill"); }

void GLCommandSink::applyBufferMemoryBarrier(const CommandBufferBarrier&)
{
    // Same as transitions: GL's implicit ordering covers the coherent host-visible
    // buffers this backend creates (FG-802: the transfer point is unmap).
}

void GLCommandSink::applyUnsupported(const Command& command)
{
    reportUnsupported("unsupported");
    (void)command;
}

} // namespace ya
