#include "GLCommandSink.h"

#include "GLPipeline.h"
#include "GLRender.h"
#include "OpenGLBuffer.h"
#include "OpenGLImage.h"
#include "OpenGLRenderResourceFactory.h"

#include <Core/Log.h>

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

GLenum compareOpOf(ECompareOp::T op)
{
    switch (op) {
    case ECompareOp::Never:          return GL_NEVER;
    case ECompareOp::Less:           return GL_LESS;
    case ECompareOp::Equal:          return GL_EQUAL;
    case ECompareOp::LessOrEqual:    return GL_LEQUAL;
    case ECompareOp::Greater:        return GL_GREATER;
    case ECompareOp::NotEqual:       return GL_NOTEQUAL;
    case ECompareOp::GreaterOrEqual: return GL_GEQUAL;
    case ECompareOp::Always:         return GL_ALWAYS;
    default:                         return GL_LESS;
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
    _pipeline    = nullptr;
    _layoutDirty = true;
    return true;
}

bool GLCommandSink::end()
{
    glFlush();
    return true;
}

void GLCommandSink::reset()
{
    _pipeline    = nullptr;
    _layoutDirty = true;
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
    static constexpr const char* kNames[] = {
        "compute pipeline",
        "descriptor sets",
        "push constants",
        "indirect draw",
        "copy",
        "fill",
        "dispatch",
        "unsupported",
        "blend state",
        "vertex format",
        "instance draw",
    };
    (void)kNames;
    YA_CORE_WARN("GL sink: '{}' is not implemented by this backend yet; the recorded command was skipped", what);
}

void GLCommandSink::applyBindPipeline(IGraphicsPipeline* pipeline)
{
    _pipeline = static_cast<GLGraphicsPipeline*>(pipeline);
    if (_pipeline == nullptr) {
        return;
    }
    _state.useProgram(_pipeline->program());
    _state.useVertexArray(_pipeline->vertexArray());

    const GraphicsPipelineCreateInfo& ci = _pipeline->getDesc();

    switch (ci.rasterizationState.cullMode) {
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
    glFrontFace(ci.rasterizationState.frontFace == EFrontFaceType::CounterClockWise ? GL_CCW : GL_CW);

    switch (ci.rasterizationState.polygonMode) {
    case EPolygonMode::Fill:  glPolygonMode(GL_FRONT_AND_BACK, GL_FILL); break;
    case EPolygonMode::Line:  glPolygonMode(GL_FRONT_AND_BACK, GL_LINE); break;
    case EPolygonMode::Point: glPolygonMode(GL_FRONT_AND_BACK, GL_POINT); break;
    }

    if (ci.depthStencilState.bDepthTestEnable) {
        glEnable(GL_DEPTH_TEST);
        glDepthMask(ci.depthStencilState.bDepthWriteEnable ? GL_TRUE : GL_FALSE);
        glDepthFunc(compareOpOf(ci.depthStencilState.depthCompareOp));
    }
    else {
        glDisable(GL_DEPTH_TEST);
        glDepthMask(GL_FALSE);
    }

    const bool blend = !ci.colorBlendState.attachments.empty() && ci.colorBlendState.attachments[0].bBlendEnable;
    if (blend) {
        glEnable(GL_BLEND);
        const ColorBlendAttachmentState& state = ci.colorBlendState.attachments[0];
        (void)state;
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    }
    else {
        glDisable(GL_BLEND);
    }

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
    OpenGLImageView* color  = nullptr;
    IImageView*      depth  = nullptr;
    uint32_t         width  = 0;
    uint32_t         height = 0;

    if (!info.attachments.colors.empty()) {
        color = static_cast<OpenGLImageView*>(info.attachments.colors.front().imageView);
        if (color != nullptr) {
            const ImageViewCreateInfo& desc = color->desc();
            (void)desc;
        }
    }
    if (info.attachments.depth.has_value()) {
        depth = info.attachments.depth->imageView;
    }
    width  = static_cast<uint32_t>(info.attachments.renderArea.extent.x);
    height = static_cast<uint32_t>(info.attachments.renderArea.extent.y);

    const GLuint framebuffer = _render.framebufferFor(color, depth, width, height);
    _state.useFramebuffer(framebuffer);

    if (width != 0 && height != 0) {
        _state.setViewport(0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height));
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
