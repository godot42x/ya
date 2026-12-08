#include "GLCommandSink.h"

#include "GLErrorCheckpoint.h"

#include "Core/Profiling/RenderCounters.h"

#include "RHI/Core/RenderingInfoUtils.h"

#include "GLDescriptorSet.h"
#include "GLPipeline.h"
#include "GLRender.h"
#include "GLUnimplemented.h"
#include "OpenGLBuffer.h"
#include "OpenGLFormat.h"
#include "OpenGLImage.h"
#include "OpenGLRenderResourceFactory.h"

#include <Core/Log.h>

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <functional>
#include <thread>
#include <cstring>
#include <format>
#include <vector>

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

/// The query that reports which texture is bound to \p target. GL has one per target
/// rather than one for "the texture unit", so this names the one that belongs to it.
GLenum bindingQueryOf(GLenum target)
{
    switch (target) {
    case GL_TEXTURE_3D:       return GL_TEXTURE_BINDING_3D;
    case GL_TEXTURE_CUBE_MAP: return GL_TEXTURE_BINDING_CUBE_MAP;
    case GL_TEXTURE_2D_ARRAY: return GL_TEXTURE_BINDING_2D_ARRAY;
    case GL_TEXTURE_2D:       return GL_TEXTURE_BINDING_2D;
    default:                  return GL_TEXTURE_BINDING_2D;
    }
}

/// Attaches one subresource of \p texture to \p attachment of the framebuffer bound to
/// \p framebufferTarget. A layered texture must go through glFramebufferTextureLayer
/// (or a cube face through glFramebufferTexture2D): attaching the whole array is not
/// something a copy region can name.
void attachSubresource(GLenum framebufferTarget, GLenum attachment, GLenum textureTarget, GLuint texture,
                       GLint level, GLint layer)
{
    if (textureTarget == GL_TEXTURE_CUBE_MAP) {
        glFramebufferTexture2D(framebufferTarget, attachment, GL_TEXTURE_CUBE_MAP_POSITIVE_X + layer, texture, level);
        return;
    }
    if (textureTarget == GL_TEXTURE_3D || textureTarget == GL_TEXTURE_2D_ARRAY) {
        glFramebufferTextureLayer(framebufferTarget, attachment, texture, level, layer);
        return;
    }
    glFramebufferTexture2D(framebufferTarget, attachment, textureTarget, texture, level);
}

/// The translator emits one uniform whose sign says whether the pass's viewport was
/// negative-height (screen space) or positive (3D scene / fullscreen). It is not a
/// push-constant member, so the sink writes it directly through the program it bound.
void uploadViewportSign(const GLGraphicsPipeline* pipeline, float sign)
{
    if (pipeline == nullptr) {
        return;
    }
    const GLint location = glGetUniformLocation(pipeline->program(), "ya_rhi_viewportYSign");
    if (location >= 0) {
        glUniform1f(location, sign);
    }
}

/// A reversed viewport is emulated by flipping the vertex's clip-space Y, which mirrors the
/// winding the rasteriser sees: a counter-clockwise triangle arrives clockwise. The pipeline
/// states the winding for the unflipped case, so the sink has to invert it here -- otherwise a
/// reversed pass with culling enabled culls the faces it meant to keep.
void applyFrontFaceForViewport(const GLGraphicsPipeline* pipeline, float sign)
{
    if (pipeline == nullptr) {
        return;
    }
    EFrontFaceType::T frontFace = pipeline->getDesc().rasterizationState.frontFace;
    if (sign < 0.0f) {
        frontFace = frontFace == EFrontFaceType::CounterClockWise ? EFrontFaceType::ClockWise
                                                                  : EFrontFaceType::CounterClockWise;
    }
    glFrontFace(frontFace == EFrontFaceType::CounterClockWise ? GL_CCW : GL_CW);
}

/// Both halves of "what the viewport did to the program": the clip-Y sign the vertex stage
/// multiplies in, and the winding that flip inverted. They change together, so they are pushed
/// together -- before every draw, not only at bind, because a viewport may change in between.
void uploadViewportState(const GLGraphicsPipeline* pipeline, float sign)
{
    uploadViewportSign(pipeline, sign);
    applyFrontFaceForViewport(pipeline, sign);
}

/// Whether two images can be blitted into one another: a blit converts colour formats
/// but cannot move between the colour and depth aspects, and a depth blit requires the
/// same format (and the same presence of stencil).
bool blitCompatible(const OpenGLImage& src, const OpenGLImage& dst, GLbitfield& mask, GLenum& attachment)
{
    const bool srcDepth = EFormat::isDepthFormat(src.getFormat());
    const bool dstDepth = EFormat::isDepthFormat(dst.getFormat());
    if (srcDepth != dstDepth) {
        YA_CORE_ERROR("GLCommandSink: copyImage cannot blit format {} into {} -- one is colour and the other depth",
                      static_cast<int>(src.getFormat()), static_cast<int>(dst.getFormat()));
        return false;
    }
    const bool srcStencil = srcDepth && glFormatHasStencil(src.getFormat());
    const bool dstStencil = dstDepth && glFormatHasStencil(dst.getFormat());
    if (srcDepth && (src.getFormat() != dst.getFormat() || srcStencil != dstStencil)) {
        YA_CORE_ERROR("GLCommandSink: copyImage cannot blit depth format {} into {} -- a depth blit requires "
                      "identical formats and stencil aspects",
                      static_cast<int>(src.getFormat()), static_cast<int>(dst.getFormat()));
        return false;
    }
    attachment = srcDepth ? (srcStencil ? GL_DEPTH_STENCIL_ATTACHMENT : GL_DEPTH_ATTACHMENT) : GL_COLOR_ATTACHMENT0;
    mask = srcDepth ? (srcStencil ? (GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT) : GL_DEPTH_BUFFER_BIT)
                    : GL_COLOR_BUFFER_BIT;
    return true;
}

} // namespace

namespace
{

std::atomic<uint32_t> gSinkInstances{0};

/// The census is a diagnostic, not a frame log: opt-in through the environment.
bool censusEnabled()
{
    static const bool enabled = std::getenv("YA_GL_CENSUS") != nullptr;
    return enabled;
}

/// Threads are named in the line the way a reader can compare them: a stable number per thread.
uint64_t currentThreadNumber()
{
    return static_cast<uint64_t>(std::hash<std::thread::id>{}(std::this_thread::get_id()));
}

void noteRecordedDraw(GLCommandSink::CensusState& state, uint32_t instance);
void noteIssuedDraw(GLCommandSink::CensusState& state, uint32_t instance);
void logFirstDrawOfPass(GLCommandSink::CensusState& state, uint32_t instance);

} // namespace

GLCommandSink::GLCommandSink(GLRender& render) : _render(render), _state(render.state()), _instance(++gSinkInstances)
{
}

void GLCommandSink::execute(const CommandStream& stream)
{
    _refusal.clear();
    _render.makeCurrent();
    replayCommands(*this, stream);
}

namespace
{

/// A draw this stream recorded but could not issue, under the name the refusal is reported by:
/// a line that says only "refused 3" would leave the reader exactly where the blank frame did.
void countRefusedDraw(GLCommandSink::DrawCensus& census, std::string& refusalNames, std::string_view reason)
{
    census.refused += 1;
    // One name per distinct reason: the line is for reading, not for counting duplicates.
    if (refusalNames.find(reason) == std::string::npos)
    {
        if (!refusalNames.empty())
        {
            refusalNames += ", ";
        }
        refusalNames += reason;
    }
}

} // namespace

void GLCommandSink::refuseCommand(std::string_view commandName)
{
    if (_refusal.empty()) {
        _refusal.assign(commandName);
    }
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
    _passHeight      = 0;
    _viewportSign      = 1.0f;
    _viewportSignDirty = true;
    _descriptorSets.clear();
    _census = CensusState{};
    return true;
}

bool GLCommandSink::end()
{
    bool complete = true;
    if (_passFramebuffer != nullptr) {
        // A pass that never ended would leave its framebuffer bound for the next stream,
        // which is invisible in the frame and wrong in the next one. Name it, then close it.
        YA_CORE_ERROR("GLCommandSink: the stream ended inside a rendering pass; the pass framebuffer is closed here");
        _passFramebuffer->end(nullptr);
        _passFramebuffer = nullptr;
        _state.useFramebuffer(0);
        complete = false;
    }
    glFlush();

    if (_census.counters.recorded > 0 || _census.counters.refused > 0)
    {
        // Opt-in: a line per command buffer would otherwise be a line per frame, and the numbers
        // only mean something while someone is asking the question.
        if (censusEnabled())
        {
            const std::string refusals =
                _census.refusalNames.empty() ? std::string{} : " (" + _census.refusalNames + ")";
            YA_CORE_INFO("[OpenGL] draw census (sink {}, thread {}): recorded {} issued {} refused {}{}", _instance,
                         currentThreadNumber(), _census.counters.recorded, _census.counters.issued, _census.counters.refused, refusals);
        }
    }
    return complete;
}

void GLCommandSink::reset()
{
    _pipeline        = nullptr;
    _layoutDirty     = true;
    _passFramebuffer = nullptr;
    _viewportSign      = 1.0f;
    _viewportSignDirty = true;
    _descriptorSets.clear();
}

bool GLCommandSink::generateMipmaps(IImage* image, EImageLayout::T baseLevelLayout, EImageLayout::T finalLayout,
                                    EMipGenerationMode mode)
{
    // GL has no image layouts to move through; the RHI names them and this backend ignores them.
    (void)baseLevelLayout;
    (void)finalLayout;
    auto* glImage = dynamic_cast<OpenGLImage*>(image);
    if (glImage == nullptr || glImage->glHandle() == 0) {
        YA_CORE_ERROR("GLCommandSink::generateMipmaps: image is not a GL texture");
        return false;
    }
    // The mode is a contract (see MipGeneration.h): name an unsupported one and refuse, rather than
    // hand it to the built-in mip-chain helper, whose reduction filter GL does not specify.
    if (mode != EMipGenerationMode::LinearBlit) {
        YA_CORE_ERROR("GLCommandSink::generateMipmaps: mip generation mode '{}' is not supported for image '{}' (format {}); refusing",
                      mipGenerationModeName(mode), glImage->label(), static_cast<int>(glImage->getFormat()));
        YA_CORE_ASSERT(false, "GLCommandSink::generateMipmaps: unsupported mip generation mode '{}'",
                       mipGenerationModeName(mode));
        return false;
    }
    if (!_render.supportsMipGeneration(glImage->getFormat(), mode)) {
        YA_CORE_ERROR("GLCommandSink::generateMipmaps: LinearBlit mip generation is not supported for image '{}' (format {}); refusing",
                      glImage->label(), static_cast<int>(glImage->getFormat()));
        YA_CORE_ASSERT(false, "GLCommandSink::generateMipmaps: LinearBlit unsupported for image '{}'",
                       glImage->label());
        return false;
    }
    const uint32_t mipLevels = glImage->getMipLevels();
    if (mipLevels <= 1) {
        return true;
    }
    const GLenum target = glImage->glTarget();
    if (target != GL_TEXTURE_2D && target != GL_TEXTURE_2D_ARRAY && target != GL_TEXTURE_CUBE_MAP) {
        // A 2D blit reduces W and H only: a 3D/cube-array chain also halves depth, which this path
        // cannot express, so it is refused by name instead of producing a wrong chain.
        YA_CORE_ERROR("GLCommandSink::generateMipmaps: image '{}' target 0x{:x} has no LinearBlit path",
                      glImage->label(), target);
        gl::reportUnimplemented("generateMipmaps of a 3D or cube-array texture");
        return false;
    }
    const uint32_t layerCount = std::max(1u, glImage->getArrayLayers());

    GLint previousRead = 0;
    GLint previousDraw = 0;
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &previousRead);
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &previousDraw);
    GLuint readFbo = 0;
    GLuint drawFbo = 0;
    glGenFramebuffers(1, &readFbo);
    glGenFramebuffers(1, &drawFbo);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, readFbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, drawFbo);
    glReadBuffer(GL_COLOR_ATTACHMENT0);
    glDrawBuffer(GL_COLOR_ATTACHMENT0);

    // One linear blit per level, per face/layer -- the same reduction Vulkan performs with
    // vkCmdBlitImage(VK_FILTER_LINEAR), so both backends build the identical chain.
    GLint    width    = static_cast<GLint>(glImage->getWidth());
    GLint    height   = static_cast<GLint>(glImage->getHeight());
    bool     complete = true;
    for (uint32_t level = 1; level < mipLevels && complete; ++level) {
        const GLint nextWidth  = std::max(1, width / 2);
        const GLint nextHeight = std::max(1, height / 2);
        for (uint32_t layer = 0; layer < layerCount; ++layer) {
            attachSubresource(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, target, glImage->glHandle(),
                              static_cast<GLint>(level - 1), static_cast<GLint>(layer));
            attachSubresource(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, target, glImage->glHandle(),
                              static_cast<GLint>(level), static_cast<GLint>(layer));
            const GLenum readStatus = glCheckFramebufferStatus(GL_READ_FRAMEBUFFER);
            const GLenum drawStatus = glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER);
            if (readStatus != GL_FRAMEBUFFER_COMPLETE || drawStatus != GL_FRAMEBUFFER_COMPLETE) {
                YA_CORE_ERROR("GLCommandSink: mip {} of '{}' cannot be attached for a blit (read 0x{:x}, draw 0x{:x})",
                              level, glImage->label(), readStatus, drawStatus);
                complete = false;
                break;
            }
            glBlitFramebuffer(0, 0, width, height, 0, 0, nextWidth, nextHeight, GL_COLOR_BUFFER_BIT, GL_LINEAR);
        }
        width  = nextWidth;
        height = nextHeight;
    }

    glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(previousRead));
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(previousDraw));
    glDeleteFramebuffers(1, &readFbo);
    glDeleteFramebuffers(1, &drawFbo);
    return complete;
}

void GLCommandSink::applyBindPipeline(IGraphicsPipeline* pipeline)
{
    incrementRenderCounterPipelineBind();
    _pipeline = static_cast<GLGraphicsPipeline*>(pipeline);
    if (_pipeline == nullptr) {
        _state.useProgram(0);
        return;
    }
    // The pipeline applies its own fixed-function state: the descriptor belongs to it,
    // and GL has no state object that could apply it later. The sink only has to know
    // which pipeline is current and that the vertex layout belongs to it.
    _pipeline->bind(getHandle());
    _layoutDirty       = true;
    _viewportSignDirty = true;
    if (_viewportSignDirty) {
        uploadViewportState(_pipeline, _viewportSign);
        _viewportSignDirty = false;
    }
}

void GLCommandSink::applyBindComputePipeline(IComputePipeline* pipeline)
{
    incrementRenderCounterPipelineBind();
    (void)pipeline;
    // A GL 3.3/4.1 context has no compute stage at all, so there is no program to bind.
    gl::reportUnimplemented("bindComputePipeline");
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
            YA_CORE_ERROR("GLCommandSink: vertex attribute {} has format {}, which this backend cannot declare",
                          attribute.location, static_cast<int>(attribute.format));
            continue;
        }
        const GLState::VertexSlot& slot      = _state.vertexSlot(attribute.bufferSlot);
        uint32_t                   stride    = 0;
        EVertexInputRate           inputRate = EVertexInputRate::Vertex;
        for (const VertexBufferDescription& desc : ci.shaderDesc.vertexBufferDescs) {
            if (desc.slot == attribute.bufferSlot) {
                stride    = desc.pitch;
                inputRate = desc.inputRate;
                break;
            }
        }
        glBindBuffer(GL_ARRAY_BUFFER, slot.buffer);
        glEnableVertexAttribArray(static_cast<GLuint>(attribute.location));
        glVertexAttribPointer(static_cast<GLuint>(attribute.location), components, type, normalized ? GL_TRUE : GL_FALSE,
                              static_cast<GLsizei>(stride),
                              reinterpret_cast<const void*>(static_cast<uintptr_t>(slot.offset + attribute.offset)));
        // The divisor is vertex-array state, exactly like the pointer above: the
        // VAO keeps it, so it must be stated for every attribute, not only the
        // instanced ones. A pipeline with a slot-1 instance stream read one
        // instance per vertex without this and every instance after the first
        // landed at whatever the next vertices described.
        glVertexAttribDivisor(static_cast<GLuint>(attribute.location),
                              inputRate == EVertexInputRate::Instance ? 1u : 0u);
    }
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, _state.indexBuffer());
    _layoutDirty = false;
}

void GLCommandSink::applyDraw(uint32_t vertexCount, uint32_t instanceCount, uint32_t firstVertex,
                              uint32_t firstInstance)
{
    incrementRenderCounterDraw();
    _census.counters.recorded += 1;
    noteRecordedDraw(_census, _instance);
    if (_pipeline == nullptr) {
        countRefusedDraw(_census.counters, _census.refusalNames, "draw with no pipeline bound");
        return;
    }
    if (firstInstance != 0) {
        // glDrawArraysInstancedBaseInstance is GL 4.2; on the 4.1 ceiling the draw would
        // start at instance 0 instead, which is a wrong frame rather than a missing one.
        gl::reportUnimplemented("draw with a base instance (GL 4.2)");
        countRefusedDraw(_census.counters, _census.refusalNames, "draw with a base instance (GL 4.2)");
        return;
    }
    if (vertexCount == 0 || instanceCount == 0) {
        return;
    }
    if (_viewportSignDirty) {
        uploadViewportState(_pipeline, _viewportSign);
        _viewportSignDirty = false;
    }
    ensureVertexLayout();
    const GLenum mode = primitiveOf(_pipeline->getDesc().primitiveType);
    _census.counters.issued += 1;
    noteIssuedDraw(_census, _instance);
    if (instanceCount == 1) {
        glDrawArrays(mode, static_cast<GLint>(firstVertex), static_cast<GLsizei>(vertexCount));
    }
    else {
        glDrawArraysInstanced(mode, static_cast<GLint>(firstVertex), static_cast<GLsizei>(vertexCount),
                              static_cast<GLsizei>(instanceCount));
    }
}

void GLCommandSink::applyDrawIndexed(uint32_t indexCount, uint32_t instanceCount, uint32_t firstIndex,
                                     int32_t vertexOffset, uint32_t firstInstance)
{
    incrementRenderCounterDrawIndexed();
    _census.counters.recorded += 1;
    noteRecordedDraw(_census, _instance);
    if (_pipeline == nullptr) {
        countRefusedDraw(_census.counters, _census.refusalNames, "indexed draw with no pipeline bound");
        return;
    }
    if (firstInstance != 0) {
        gl::reportUnimplemented("indexed draw with a base instance (GL 4.2)");
        countRefusedDraw(_census.counters, _census.refusalNames, "indexed draw with a base instance (GL 4.2)");
        return;
    }
    if (indexCount == 0 || instanceCount == 0) {
        return;
    }
    if (_viewportSignDirty) {
        uploadViewportState(_pipeline, _viewportSign);
        _viewportSignDirty = false;
    }
    if (_state.indexBuffer() == 0) {
        YA_CORE_ERROR("GLCommandSink: indexed draw with no index buffer bound");
        refuseCommand("drawIndexed");
        countRefusedDraw(_census.counters, _census.refusalNames, "indexed draw with no index buffer");
        return;
    }
    ensureVertexLayout();
    const GLenum   mode       = primitiveOf(_pipeline->getDesc().primitiveType);
    const GLenum   indexType  = _state.indexUses16Bit() ? GL_UNSIGNED_SHORT : GL_UNSIGNED_INT;
    const uint64_t indexBytes = _state.indexUses16Bit() ? 2 : 4;
    const auto*    offset =
        reinterpret_cast<const void*>(static_cast<uintptr_t>(_state.indexOffset() + indexBytes * firstIndex));
    if (vertexOffset != 0 &&
        ((instanceCount == 1 && !gl::drawElementsBaseVertex) ||
         (instanceCount != 1 && !gl::drawElementsInstancedBaseVertex))) {
        refuseCommand("drawIndexed");
        countRefusedDraw(_census.counters, _census.refusalNames, "base-vertex draw is not available");
        return;
    }
    _census.counters.issued += 1;
    noteIssuedDraw(_census, _instance);
    if (vertexOffset == 0) {
        if (instanceCount == 1) {
            glDrawElements(mode, static_cast<GLsizei>(indexCount), indexType, offset);
        }
        else {
            glDrawElementsInstanced(mode, static_cast<GLsizei>(indexCount), indexType, offset,
                                    static_cast<GLsizei>(instanceCount));
        }
        return;
    }
    if (instanceCount == 1) {
        gl::drawElementsBaseVertex(mode, static_cast<GLsizei>(indexCount), indexType, offset, vertexOffset);
    }
    else {
        gl::drawElementsInstancedBaseVertex(mode, static_cast<GLsizei>(indexCount), indexType, offset,
                                            static_cast<GLsizei>(instanceCount), vertexOffset);
    }
}

void GLCommandSink::applyDrawIndirect(IBuffer*, uint64_t, uint32_t drawCount, uint32_t)
{
    incrementRenderCounterIndirectDraw(std::max(1u, drawCount));
    _census.counters.recorded += 1;
    noteRecordedDraw(_census, _instance);
    countRefusedDraw(_census.counters, _census.refusalNames, "drawIndirect");
    // ARB_draw_indirect is GL 4.0, but the portable floor this backend declares is 3.3 and
    // the RHI's drawIndirect capability is false here, so nothing should reach this.
    gl::reportUnimplemented("drawIndirect");
}

void GLCommandSink::applyDrawIndexedIndirect(IBuffer*, uint64_t, uint32_t drawCount, uint32_t)
{
    incrementRenderCounterIndirectDraw(std::max(1u, drawCount));
    _census.counters.recorded += 1;
    noteRecordedDraw(_census, _instance);
    countRefusedDraw(_census.counters, _census.refusalNames, "drawIndexedIndirect");
    gl::reportUnimplemented("drawIndexedIndirect");
}

void GLCommandSink::applyDrawIndexedIndirectCount(const CommandIndirectCount& info)
{
    incrementRenderCounterIndirectDraw(std::max(1u, info.maxDrawCount));
    _census.counters.recorded += 1;
    noteRecordedDraw(_census, _instance);
    countRefusedDraw(_census.counters, _census.refusalNames, "drawIndexedIndirectCount");
    gl::reportUnimplemented("drawIndexedIndirectCount");
}

void GLCommandSink::applySetViewport(float x, float y, float width, float height, float minDepth, float maxDepth)
{
    // The RHI viewport carries a depth window and Vulkan applies it in vkCmdSetViewport. Dropping
    // it here made the two backends test against different ranges while both reported success --
    // a declared contract with one backend honouring it. Refused rather than clamped, for the same
    // reason as the rectangle: GL would silently use a different value than the pass asked for.
    if (minDepth > maxDepth || minDepth < 0.0f || maxDepth > 1.0f) {
        YA_CORE_ERROR("GLCommandSink: viewport depth range [{}, {}] has no GL equivalent: window depth is "
                      "clamped to [0, 1], so the pass would test against a range it did not ask for",
                      minDepth, maxDepth);
        return;
    }
    std::string refusal;
    const std::optional<GLViewportRect> rect = glViewportForGL(x, y, width, height, &refusal);
    if (!rect.has_value()) {
        // Named, not clamped: a rectangle GL has no legal equivalent for is the caller's mistake, and
        // an adjusted one would draw where the pass did not ask.
        YA_CORE_ERROR("GLCommandSink: viewport ({}, {}, {}, {}) has no GL equivalent: {}", x, y, width, height, refusal);
        return;
    }
    _state.setViewport(rect->x, rect->y, rect->width, rect->height);
    _state.setDepthRange(minDepth, maxDepth);
    _viewportSign      = rect->ySign;
    _viewportSignDirty = true;
}

void GLCommandSink::applySetScissor(int32_t x, int32_t y, uint32_t width, uint32_t height)
{
    _state.setScissorEnabled(width != 0 && height != 0);
    // RHI scissor rectangles are top-left origin, like the framebuffer an RHI image describes;
    // glScissor measures from GL's bottom-left. Flip the row here, once, rather than making
    // every screen-space producer carry two coordinate systems -- but only when this pass's
    // viewport leaves storage row 0 at GL's bottom, which is what the flip undoes. A reversed
    // viewport already puts row 0 at GL's bottom, so flipping there lands the clip in the other
    // half of the target: a screen-space HUD clipped to the top would lose every fragment.
    const bool    bFlipRow = _passHeight > 0 && _viewportSign > 0.0f;
    const int32_t scissorY =
        bFlipRow ? _passHeight - y - static_cast<int32_t>(height) : y;
    _state.setScissor(x, scissorY, width, height);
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
    if (!gl::polygonMode) {
        if (polygonMode != EPolygonMode::Fill && !_warnedPolygonMode) {
            _warnedPolygonMode = true;
            YA_CORE_WARN("GLCommandSink: polygon mode {} has no GLES entry point; filling instead",
                         static_cast<int>(polygonMode));
        }
        return;
    }
    switch (polygonMode) {
    case EPolygonMode::Fill: gl::polygonMode(GL_FRONT_AND_BACK, GL_FILL); break;
    case EPolygonMode::Line: gl::polygonMode(GL_FRONT_AND_BACK, GL_LINE); break;
    case EPolygonMode::Point: gl::polygonMode(GL_FRONT_AND_BACK, GL_POINT); break;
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

void GLCommandSink::applyPushConstants(IPipelineLayout* pipelineLayout, EShaderStage::T stages, uint32_t offset, uint32_t size,
                                        const void* data)
{
    // GL has no push-constant stage: the bytes become uniform values of the bound program, one
    // member at a time. Without that program there is no member table to write into, and writing
    // into whatever program is current would be the silent substitution this backend refuses.
    if (_pipeline == nullptr || _pipeline->program() == 0) {
        refuseCommand("push constants without a bound program");
        return;
    }
    (void)pipelineLayout; // the program resolved its members against this layout at link time
    if (!_pipeline->applyPushConstants(stages, offset, size, data)) {
        refuseCommand("push constants the linked program cannot take");
    }
}

void GLCommandSink::applyDebugBeginLabel(const char*, const float*) {}
void GLCommandSink::applyDebugEndLabel() {}

void GLCommandSink::applyBeginGpuPass(const char* passName)
{
    _census.labels.push_back(passName != nullptr ? std::string_view(passName) : std::string_view{});
    _census.passDrawLogged = false;
}

void GLCommandSink::applyEndGpuPass()
{
    if (!_census.labels.empty())
    {
        _census.labels.pop_back();
    }
    _census.passDrawLogged = false;
}

namespace
{

std::string_view currentPassLabel(const GLCommandSink::CensusState& state)
{
    for (auto it = state.labels.rbegin(); it != state.labels.rend(); ++it)
    {
        if (!it->empty() && *it != "None")
        {
            return *it;
        }
    }
    return {};
}

void noteRecordedDraw(GLCommandSink::CensusState& state, uint32_t instance)
{
    if (!currentPassLabel(state).empty())
    {
        return;
    }
    state.unlabelledDraws += 1;
    if (censusEnabled() && !state.unlabelledWarned)
    {
        state.unlabelledWarned = true;
        YA_CORE_WARN("[OpenGL] draw with no pass label (sink {}); it cannot be attributed to a pass", instance);
    }
}

void noteIssuedDraw(GLCommandSink::CensusState& state, uint32_t instance)
{
    if (!censusEnabled() || currentPassLabel(state).empty())
    {
        return;
    }
    state.passDraws += 1;
    if (state.passDrawLogged)
    {
        return;
    }
    state.passDrawLogged = true;
    logFirstDrawOfPass(state, instance);
}

/// What a pass declares: the attachments it renders into, at the size it renders them. This is the
/// part a command-buffer total cannot answer -- which pass writes the image a capture reads.
std::string describeAttachments(const RenderingInfo& info)
{
    const int   width  = static_cast<int>(info.attachments.renderArea.extent.x);
    const int   height = static_cast<int>(info.attachments.renderArea.extent.y);
    std::string line;

    auto        appendOne = [&line](const RenderAttachment& attachment, const char* kind, int w, int h, bool named)
    {
        if (!line.empty())
        {
            line += ", ";
        }
        line += kind;
        const auto* image = dynamic_cast<OpenGLImage*>(attachment.image);
        line += image != nullptr ? std::to_string(image->glHandle()) : std::string("?");
        if (named)
        {
            line += " (" + std::to_string(w) + "x" + std::to_string(h);
            if (image != nullptr)
            {
                line += ", format " + std::to_string(static_cast<int>(image->getFormat()));
            }
            line += attachment.loadOp == EAttachmentLoadOp::Clear ? ", clear)" : ", load)";
        }
    };
    for (const RenderAttachment& attachment : info.attachments.colors)
    {
        appendOne(attachment, "colour ", width, height, true);
    }
    if (info.attachments.depth.has_value())
    {
        appendOne(*info.attachments.depth, "depth ", width, height, true);
    }
    return line;
}

void logPassLine(const GLCommandSink::CensusState& state)
{
    if (state.passLine.empty())
    {
        return;
    }
    YA_CORE_INFO("[OpenGL] pass '{}': {} draw{} -> {}", state.passLabel, state.passDraws,
                 state.passDraws == 1 ? "" : "s", state.passLine);
}

void logFirstDrawOfPass(GLCommandSink::CensusState& state, uint32_t instance)
{    GLint viewport[4]{};
    GLint scissor[4]{};
    GLint drawFramebuffer = 0;
    glGetIntegerv(GL_VIEWPORT, viewport);
    glGetIntegerv(GL_SCISSOR_BOX, scissor);
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &drawFramebuffer);
    YA_CORE_INFO("[OpenGL] first draw in pass '{}' (sink {}, thread {}): viewport {}x{}@{},{} scissor {}x{}@{},{} "
                 "blend {} depthTest {} fbo {}",
                 currentPassLabel(state), instance, currentThreadNumber(), viewport[2], viewport[3], viewport[0], viewport[1],
                 scissor[2], scissor[3], scissor[0], scissor[1], glIsEnabled(GL_BLEND) ? "on" : "off",
                 glIsEnabled(GL_DEPTH_TEST) ? "on" : "off", drawFramebuffer);
}

} // namespace

void GLCommandSink::applyBeginRendering(const RenderingInfo& info)
{
    // A raster rendering is this engine's pass boundary: the graph labels it, and so does the
    // compose chain. Its label is the pass name the census reports, more specific than the
    // enclosing GPU pass (a graph pass may open several raster renderings).
    if (_census.inPass)
    {
        // The inner pass takes the record over. The count is a correctness fact and stays on; the
        // message is diagnostic and follows the same switch as the rest of the census output.
        _census.overlaps += 1;
        if (censusEnabled())
        {
            YA_CORE_WARN("[OpenGL] pass '{}' begins while '{}' is still open (sink {}); discarding its {} draws",
                         info.label, _census.passLabel, _instance, _census.passDraws);
        }
    }
    _census.labels.push_back(info.label);
    _census.passDrawLogged = false;
    _census.passDraws      = 0;
    _census.passLine.clear();
    _census.inPass    = true;
    // The label is the begin's, not the end's: a caller may end with a default-constructed
    // RenderingInfo, and a line that says "None" for a pass that named itself is worse than none.
    _census.passLabel = info.label;
    if (censusEnabled())
    {
        _census.passLine = describeAttachments(info);
    }
    const float width  = std::max(info.attachments.renderArea.extent.x, 0.0f);
    const float height = std::max(info.attachments.renderArea.extent.y, 0.0f);
    _passHeight        = static_cast<int32_t>(height);

    // The pass's attachments ARE a framebuffer, so they become one: GLFrameBuffer is the
    // only object in this backend that creates FBOs, which keeps the texture -> attachment
    // mapping in one place.
    FrameBufferCreateInfo createInfo;
    createInfo.label  = "GL dynamic rendering";
    createInfo.width  = static_cast<uint32_t>(width);
    createInfo.height = static_cast<uint32_t>(height);
    for (const RenderAttachment& attachment : info.attachments.colors) {
        auto* view = dynamic_cast<OpenGLImageView*>(attachment.imageView);
        if (view != nullptr && view->imageShared()) {
            createInfo.colorImages.push_back(view->imageShared());
            // The layer and the mip both belong to the view: an array or cube-array image is attached
            // one layer at a time, and a pass that renders into one mip level must attach that level or
            // it silently writes level 0. Dropping the layer is what made the depth-only shadow FBOs
            // incomplete; dropping the mip is what made the IBL prefilter mips disagree with Vulkan's.
            createInfo.colorLayers.push_back(view->desc().baseArrayLayer);
            createInfo.colorMips.push_back(view->desc().baseMipLevel);
        }
    }
    if (info.attachments.depth.has_value()) {
        if (auto* depthView = dynamic_cast<OpenGLImageView*>(info.attachments.depth->imageView); depthView != nullptr) {
            createInfo.depthImages = depthView->imageShared();
            createInfo.depthLayer  = depthView->desc().baseArrayLayer;
            createInfo.depthMip    = depthView->desc().baseMipLevel;
        }
    }

    _passFramebuffer = _render.frameBufferCache().acquire(createInfo);
    if (_passFramebuffer == nullptr || !_passFramebuffer->begin(nullptr)) {
        // The framebuffer already named why (an incomplete FBO logs its status). Binding
        // nothing is better than writing into whatever was bound last.
        _state.useFramebuffer(0);
    }

    if (width != 0.0f && height != 0.0f) {
        _state.setViewport(0.0f, 0.0f, width, height);
        _state.setScissorEnabled(false);
    }

    // Load-op clears are not ordinary draws: they must ignore whatever write masks and
    // scissor the previous pipeline left behind, and a colour clear must name its own
    // draw-buffer index so an MRT pass does not clear every attachment to the last
    // colour. glClearBuffer* also lets a depth/stencil view clear only its aspect.
    glDisable(GL_SCISSOR_TEST);
    _state.setScissorEnabled(false);

    GLboolean colorWrite[4] = {GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE};
    glGetBooleanv(GL_COLOR_WRITEMASK, colorWrite);
    GLboolean depthWrite = GL_TRUE;
    glGetBooleanv(GL_DEPTH_WRITEMASK, &depthWrite);
    GLint stencilWrite = 0;
    glGetIntegerv(GL_STENCIL_WRITEMASK, &stencilWrite);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glDepthMask(GL_TRUE);
    glStencilMask(0xFFu);

    for (size_t index = 0; index < info.attachments.colors.size(); ++index) {
        const RenderAttachment& attachment = info.attachments.colors[index];
        if (attachment.loadOp != EAttachmentLoadOp::Clear) {
            continue;
        }
        const ClearColorValue& clear = attachment.clearValue.color;
        const GLfloat          value[4] = {clear.r, clear.g, clear.b, clear.a};
        const IImage* image = attachment.image != nullptr
                                  ? attachment.image
                                  : (attachment.imageView != nullptr ? attachment.imageView->getImage() : nullptr);
        if (image != nullptr && image->getFormat() == EFormat::R32_UINT) {
            const GLuint integerValue[4] = {static_cast<GLuint>(value[0]), static_cast<GLuint>(value[1]),
                                            static_cast<GLuint>(value[2]), static_cast<GLuint>(value[3])};
            glClearBufferuiv(GL_COLOR, static_cast<GLint>(index), integerValue);
        }
        else {
            glClearBufferfv(GL_COLOR, static_cast<GLint>(index), value);
        }
    }

    if (info.attachments.depth.has_value() && info.attachments.depth->loadOp == EAttachmentLoadOp::Clear) {
        const ClearValue& clear = info.attachments.depth->clearValue;
        const GLfloat     depth = clear.isDepthStencil ? clear.depthStencil.depth : 1.0f;
        const GLint       stencil = clear.isDepthStencil ? static_cast<GLint>(clear.depthStencil.stencil) : 0;
        ImageSubresourceRange range{};
        const EImageAspect::T aspect = tryResolveRenderAttachmentSubresourceRange(*info.attachments.depth, range)
                                           ? static_cast<EImageAspect::T>(range.aspectMask)
                                           : EImageAspect::Depth;
        if (aspect == EImageAspect::DepthStencil) {
            glClearBufferfi(GL_DEPTH_STENCIL, 0, depth, stencil);
        }
        else if (aspect == EImageAspect::Stencil) {
            const GLint value[4] = {stencil, 0, 0, 0};
            glClearBufferiv(GL_STENCIL, 0, value);
        }
        else {
            glClearBufferfv(GL_DEPTH, 0, &depth);
        }
    }

    glColorMask(colorWrite[0], colorWrite[1], colorWrite[2], colorWrite[3]);
    glDepthMask(depthWrite);
    glStencilMask(static_cast<GLuint>(stencilWrite));
}

void GLCommandSink::applyEndRendering(const RenderingInfo& info)
{
    if (censusEnabled())
    {
        if (_census.inPass)
        {
            logPassLine(_census);
        }
        else
        {
            // No begin on this sink: printing numbers here would hand them to a pass that did not
            // record them, which is exactly how a phantom draw survives a review.
            YA_CORE_WARN("[OpenGL] pass '{}' ends without a begin on sink {}; its count belongs to another pass",
                         info.label, _instance);
        }
    }
    _census.inPass = false;
    _census.passLine.clear();
    _census.passLabel.clear();
    _census.passDraws = 0;
    (void)info;
    if (!_census.labels.empty())
    {
        _census.labels.pop_back();
    }
    _census.passDrawLogged = false;
    if (_passFramebuffer != nullptr) {
        _passFramebuffer->end(nullptr);
        // Not deleting it: the cache owns the name and the next pass with the same
        // attachments reuses it.
        _passFramebuffer = nullptr;
    }
    _passHeight = 0;
    _state.useFramebuffer(0);
}

void GLCommandSink::applyBindDescriptorSets(const CommandDescriptorBinding& binding)
{
    incrementRenderCounterDescriptorBind();
    if (binding.bindPoint != ECommandBindPoint::Graphics) {
        gl::reportUnimplemented("compute descriptor-set binding");
        return;
    }
    if (_pipeline == nullptr) {
        YA_CORE_ERROR("GLCommandSink: bindDescriptorSets with no pipeline bound; the sets cannot be addressed");
        refuseCommand("bindDescriptorSets");
        return;
    }
    if (!binding.offsets.empty()) {
        // The RHI declares no dynamic descriptor type, so there is no binding these offsets
        // could belong to. Applying them positionally would invent an order the caller did
        // not state.
        gl::reportUnimplemented("dynamic descriptor offsets");
        return;
    }
    const std::size_t first  = binding.firstSet;
    const std::size_t needed = first + binding.sets.size();
    if (_descriptorSets.size() < needed) {
        _descriptorSets.resize(needed);
    }
    for (std::size_t index = 0; index < binding.sets.size(); ++index) {
        _descriptorSets[first + index] = binding.sets[index];
    }
    // One path from a recorded bind to GL state: the pipeline owns which point/unit each
    // (set, binding) got, and the device's helper installs the descriptors there.
    _render.descriptorHelper().bindDescriptorSets(*_pipeline, _descriptorSets);
}

void GLCommandSink::applyDispatch(uint32_t, uint32_t, uint32_t)
{
    incrementRenderCounterDispatch();
    gl::reportUnimplemented("dispatch");
}

void GLCommandSink::applyDispatchIndirect(IBuffer*, uint64_t)
{
    incrementRenderCounterDispatchIndirect();
    gl::reportUnimplemented("dispatchIndirect");
}

void GLCommandSink::applyCopyBuffer(const CommandBufferCopy& copy)
{
    if (copy.src == nullptr || copy.dst == nullptr || copy.size == 0) {
        return;
    }
    auto* src = dynamic_cast<OpenGLBuffer*>(copy.src);
    auto* dst = dynamic_cast<OpenGLBuffer*>(copy.dst);
    if (src == nullptr || dst == nullptr || src->glHandle() == 0 || dst->glHandle() == 0) {
        YA_CORE_ERROR("GLCommandSink: copyBuffer with a buffer that is not a GL resource");
        return;
    }
    if (copy.srcOffset + copy.size > src->getSize() || copy.dstOffset + copy.size > dst->getSize()) {
        YA_CORE_ERROR("GLCommandSink: copyBuffer [{}, {}) does not fit src {} / dst {} bytes", copy.srcOffset,
                      copy.srcOffset + copy.size, src->getSize(), dst->getSize());
        return;
    }
    GLint previousRead  = 0;
    GLint previousWrite = 0;
    glGetIntegerv(GL_COPY_READ_BUFFER_BINDING, &previousRead);
    glGetIntegerv(GL_COPY_WRITE_BUFFER_BINDING, &previousWrite);
    glBindBuffer(GL_COPY_READ_BUFFER, src->glHandle());
    glBindBuffer(GL_COPY_WRITE_BUFFER, dst->glHandle());
    glCopyBufferSubData(GL_COPY_READ_BUFFER, GL_COPY_WRITE_BUFFER, static_cast<GLintptr>(copy.srcOffset),
                        static_cast<GLintptr>(copy.dstOffset), static_cast<GLsizeiptr>(copy.size));
    glBindBuffer(GL_COPY_READ_BUFFER, static_cast<GLuint>(previousRead));
    glBindBuffer(GL_COPY_WRITE_BUFFER, static_cast<GLuint>(previousWrite));
}

void GLCommandSink::applyCopyImage(const CommandImageCopy& copy)
{
    auto* src = dynamic_cast<OpenGLImage*>(copy.src);
    auto* dst = dynamic_cast<OpenGLImage*>(copy.dst);
    if (src == nullptr || dst == nullptr || src->glHandle() == 0 || dst->glHandle() == 0) {
        YA_CORE_ERROR("GLCommandSink: copyImage with an image that is not a GL resource");
        return;
    }
    if (src->glTarget() == GL_TEXTURE_3D || dst->glTarget() == GL_TEXTURE_3D) {
        // A blit names a plane; a volume copy would silently keep one slice of it.
        gl::reportUnimplemented("copyImage of a 3D image");
        return;
    }
    GLbitfield mask       = 0;
    GLenum     attachment = GL_COLOR_ATTACHMENT0;
    if (!blitCompatible(*src, *dst, mask, attachment)) {
        return;
    }

    GLint previousRead  = 0;
    GLint previousDraw  = 0;
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &previousRead);
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &previousDraw);
    GLuint readFbo = 0;
    GLuint drawFbo = 0;
    glGenFramebuffers(1, &readFbo);
    glGenFramebuffers(1, &drawFbo);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, readFbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, drawFbo);
    for (const ImageCopy& region : copy.regions) {
        if (region.extentDepth > 1) {
            gl::reportUnimplemented("copyImage with extentDepth > 1");
            continue;
        }
        const uint32_t layerCount = std::max(1u, region.srcSubresource.layerCount);
        if (region.dstSubresource.layerCount != 0 && region.dstSubresource.layerCount != layerCount) {
            YA_CORE_ERROR("GLCommandSink: copyImage region copies {} layers into {}", layerCount,
                          region.dstSubresource.layerCount);
            continue;
        }
        // A blit moves one plane per call, so a layered region is copied layer by layer.
        for (uint32_t layer = 0; layer < layerCount; ++layer) {
            attachSubresource(GL_READ_FRAMEBUFFER, attachment, src->glTarget(), src->glHandle(),
                              static_cast<GLint>(region.srcSubresource.mipLevel),
                              static_cast<GLint>(region.srcSubresource.baseArrayLayer + layer));
            attachSubresource(GL_DRAW_FRAMEBUFFER, attachment, dst->glTarget(), dst->glHandle(),
                              static_cast<GLint>(region.dstSubresource.mipLevel),
                              static_cast<GLint>(region.dstSubresource.baseArrayLayer + layer));
            const GLint x0 = region.srcOffsetX;
            const GLint y0 = region.srcOffsetY;
            const GLint x1 = x0 + static_cast<GLint>(region.extentWidth);
            const GLint y1 = y0 + static_cast<GLint>(region.extentHeight);
            glBlitFramebuffer(x0, y0, x1, y1, region.dstOffsetX, region.dstOffsetY,
                              region.dstOffsetX + static_cast<GLint>(region.extentWidth),
                              region.dstOffsetY + static_cast<GLint>(region.extentHeight), mask, GL_NEAREST);
        }
    }
    glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(previousRead));
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(previousDraw));
    glDeleteFramebuffers(1, &readFbo);
    glDeleteFramebuffers(1, &drawFbo);
}

void GLCommandSink::applyCopyBufferToImage(const CommandBufferImageCopy& copy)
{
    auto* buffer = dynamic_cast<OpenGLBuffer*>(copy.buffer);
    auto* image  = dynamic_cast<OpenGLImage*>(copy.image);
    if (buffer == nullptr || image == nullptr || buffer->glHandle() == 0 || image->glHandle() == 0) {
        YA_CORE_ERROR("GLCommandSink: copyBufferToImage with a resource that is not GL");
        return;
    }
    GLenum internal = 0;
    GLenum external = 0;
    GLenum type     = 0;
    if (!glFormatOf(image->getFormat(), internal, external, type)) {
        YA_CORE_ERROR("GLCommandSink: copyBufferToImage: format {} has no GL mapping",
                      static_cast<int>(image->getFormat()));
        return;
    }
    if (glFormatIsCompressed(image->getFormat())) {
        gl::reportUnimplemented("copyBufferToImage into a compressed texture");
        return;
    }

    const GLenum imageTarget = image->glTarget();
    GLint        previousUnit = GL_TEXTURE0;
    GLint        previousUnpack = 0;
    GLint        previousTexture = 0;
    glGetIntegerv(GL_ACTIVE_TEXTURE, &previousUnit);
    glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING, &previousUnpack);
    glActiveTexture(GL_TEXTURE0);
    glGetIntegerv(bindingQueryOf(imageTarget), &previousTexture);
    glBindTexture(imageTarget, image->glHandle());
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, buffer->glHandle());
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);

    for (const BufferImageCopy& region : copy.regions) {
        if (region.imageExtentWidth == 0 || region.imageExtentHeight == 0) {
            continue;
        }
        glPixelStorei(GL_UNPACK_ROW_LENGTH, static_cast<GLint>(region.bufferRowLength));
        glPixelStorei(GL_UNPACK_IMAGE_HEIGHT, static_cast<GLint>(region.bufferImageHeight));
        // The offset travels as a buffer-object offset: the pixels are not in client memory.
        const auto* pixels = reinterpret_cast<const void*>(static_cast<uintptr_t>(region.bufferOffset));
        const GLint level  = static_cast<GLint>(region.imageSubresource.mipLevel);
        if (imageTarget == GL_TEXTURE_CUBE_MAP) {
            // Each face is its own texture target. The staging buffer puts the faces back
            // to back, so the face's source pointer must advance by its pitched row size;
            // using the region offset for every face uploads face 0 six times.
            const uint32_t layerCount = std::max(1u, region.imageSubresource.layerCount);
            const uint32_t width = region.imageExtentWidth;
            const uint32_t height = region.imageExtentHeight;
            const uint32_t pixelSize = static_cast<uint32_t>(EFormat::getPixelSize(image->getFormat()));
            const uint64_t rowPixels = region.bufferRowLength != 0 ? region.bufferRowLength : width;
            const uint64_t rowBytes = rowPixels * pixelSize;
            const uint64_t faceBytes = rowBytes * height;
            const auto* base = reinterpret_cast<const std::byte*>(pixels);
            for (uint32_t face = 0; face < layerCount; ++face) {
                const GLenum faceTarget =
                    GL_TEXTURE_CUBE_MAP_POSITIVE_X + region.imageSubresource.baseArrayLayer + face;
                const auto* facePixels = base + static_cast<std::size_t>(faceBytes) * face;
                if (rowPixels == width) {
                    glTexSubImage2D(faceTarget, level, region.imageOffsetX, region.imageOffsetY,
                                    static_cast<GLsizei>(width), static_cast<GLsizei>(height), external, type,
                                    facePixels);
                    continue;
                }
                // A pitched source cannot be described by one PBO offset and row length
                // when the destination is a face target; normalize it to rows.
                glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
                for (uint32_t row = 0; row < height; ++row) {
                    glTexSubImage2D(faceTarget, level, region.imageOffsetX, region.imageOffsetY + row,
                                    static_cast<GLsizei>(width), 1, external, type,
                                    facePixels + static_cast<std::size_t>(rowBytes) * row);
                }
                glPixelStorei(GL_UNPACK_ROW_LENGTH, static_cast<GLint>(region.bufferRowLength));
            }
            continue;
        }
        if (imageTarget == GL_TEXTURE_3D || imageTarget == GL_TEXTURE_2D_ARRAY || imageTarget == GL_TEXTURE_CUBE_MAP_ARRAY) {
            // A cube array's layer index is its face: 0..5 the first cube, 6..11 the next.
            const uint32_t depth = imageTarget == GL_TEXTURE_3D ? std::max(1u, region.imageExtentDepth)
                                                                : std::max(1u, region.imageSubresource.layerCount);
            const GLint    z     = imageTarget == GL_TEXTURE_3D ? region.imageOffsetZ
                                                                : static_cast<GLint>(region.imageSubresource.baseArrayLayer);
            glTexSubImage3D(imageTarget, level, region.imageOffsetX, region.imageOffsetY, z,
                            static_cast<GLsizei>(region.imageExtentWidth),
                            static_cast<GLsizei>(region.imageExtentHeight), static_cast<GLsizei>(depth), external, type,
                            pixels);
            continue;
        }
        if (region.imageSubresource.baseArrayLayer != 0) {
            YA_CORE_ERROR("GLCommandSink: copyBufferToImage targets layer {} of a 2D texture", region.imageSubresource.baseArrayLayer);
            continue;
        }
        glTexSubImage2D(imageTarget, level, region.imageOffsetX, region.imageOffsetY,
                        static_cast<GLsizei>(region.imageExtentWidth),
                        static_cast<GLsizei>(region.imageExtentHeight), external, type, pixels);
    }

    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    YA_GL_PROBE("GLCommandSink.copyBufferToImage");
    glPixelStorei(GL_UNPACK_IMAGE_HEIGHT, 0);
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, static_cast<GLuint>(previousUnpack));
    glBindTexture(imageTarget, static_cast<GLuint>(previousTexture));
    glActiveTexture(static_cast<GLenum>(previousUnit));
}

void GLCommandSink::applyCopyImageToBuffer(const CommandImageBufferCopy& copy)
{
    auto* image  = dynamic_cast<OpenGLImage*>(copy.image);
    auto* buffer = dynamic_cast<OpenGLBuffer*>(copy.buffer);
    if (image == nullptr || buffer == nullptr || image->glHandle() == 0 || buffer->glHandle() == 0) {
        YA_CORE_ERROR("GLCommandSink: copyImageToBuffer with a resource that is not GL");
        return;
    }
    GLenum internal = 0;
    GLenum external = 0;
    GLenum type     = 0;
    if (!glFormatOf(image->getFormat(), internal, external, type)) {
        YA_CORE_ERROR("GLCommandSink: copyImageToBuffer: format {} has no GL mapping",
                      static_cast<int>(image->getFormat()));
        return;
    }
    const bool depthRead = EFormat::isDepthFormat(image->getFormat());

    // Core GL has no glGetTexImage: the texture is attached to a read framebuffer and read
    // with glReadPixels. A host-visible destination is written straight into its CPU copy
    // (unmap is where that copy reaches the GPU, per FG-802); a GPU-only one is read
    // through GL_PIXEL_PACK_BUFFER.
    const bool bCpuTarget = buffer->isHostVisible();
    std::byte* cpuCopy    = nullptr;
    if (bCpuTarget) {
        cpuCopy = buffer->map<std::byte>();
        if (cpuCopy == nullptr) {
            YA_CORE_ERROR("GLCommandSink: copyImageToBuffer could not map the {} byte destination '{}'",
                          buffer->getSize(), buffer->getName());
            return;
        }
    }

    GLint  previousRead = 0;
    GLint  previousPack = 0;
    GLuint fbo          = 0;
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &previousRead);
    glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &previousPack);
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, fbo);
    if (!bCpuTarget) {
        glBindBuffer(GL_PIXEL_PACK_BUFFER, buffer->glHandle());
    }
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadBuffer(depthRead ? GL_NONE : GL_COLOR_ATTACHMENT0);
    const GLenum attachment = depthRead ? GL_DEPTH_ATTACHMENT : GL_COLOR_ATTACHMENT0;

    for (const BufferImageCopy& region : copy.regions) {
        if (region.imageExtentWidth == 0 || region.imageExtentHeight == 0) {
            continue;
        }
        attachSubresource(GL_READ_FRAMEBUFFER, attachment, image->glTarget(), image->glHandle(),
                          static_cast<GLint>(region.imageSubresource.mipLevel),
                          static_cast<GLint>(region.imageSubresource.baseArrayLayer));
        glPixelStorei(GL_PACK_ROW_LENGTH, static_cast<GLint>(region.bufferRowLength));
        void* destination = nullptr;
        const uint32_t pixelSize = static_cast<uint32_t>(EFormat::getPixelSize(image->getFormat()));
        if (bCpuTarget) {
            const uint64_t end = region.bufferOffset +
                                 static_cast<uint64_t>(region.imageExtentWidth) * pixelSize * region.imageExtentHeight;
            if (end > buffer->getSize()) {
                YA_CORE_ERROR("GLCommandSink: copyImageToBuffer region [{}..{}) does not fit the {} byte buffer",
                              region.bufferOffset, end, buffer->getSize());
                continue;
            }
            destination = cpuCopy + region.bufferOffset;
        }
        else {
            destination = reinterpret_cast<void*>(static_cast<uintptr_t>(region.bufferOffset));
        }
        glReadPixels(region.imageOffsetX, region.imageOffsetY, static_cast<GLsizei>(region.imageExtentWidth),
                     static_cast<GLsizei>(region.imageExtentHeight), external, type, destination);
    }

    glPixelStorei(GL_PACK_ROW_LENGTH, 0);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, static_cast<GLuint>(previousPack));
    glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(previousRead));
    glDeleteFramebuffers(1, &fbo);
    if (bCpuTarget) {
        // One transfer for the whole buffer: GL has no per-range unmap. The pixels were
        // written into the CPU mirror, and a GpuToCpu map() downloads the GPU copy; leaving
        // them only in the mirror would make the next map() overwrite this readback with the
        // stale buffer contents. Upload so the buffer, not the map call, owns the result.
        buffer->unmap();
        buffer->commitCpuCopy();
    }
}

void GLCommandSink::applyTransitionImageLayout(const CommandImageTransition& transition)
{
    // GL has no image layout: the driver orders reads and writes of one object, and the
    // only state a transition changes is the RHI's own layout mirror. Kept as a registered
    // no-op so the stream's shape is unchanged and a reader can see the call did nothing
    // *here*, rather than assuming GL honoured it.
    gl::reportUnimplemented("transitionImageLayout (GL has no image layout)");
    if (auto* image = dynamic_cast<OpenGLImage*>(transition.image); image != nullptr) {
        image->setCompatibilityLayout(transition.newLayout);
    }
}

void GLCommandSink::applyFillBuffer(const CommandFillBuffer& fill)
{
    auto* target = dynamic_cast<OpenGLBuffer*>(fill.buffer);
    if (target == nullptr || target->glHandle() == 0) {
        YA_CORE_ERROR("GLCommandSink: fillBuffer with a buffer that is not a GL resource");
        return;
    }
    // glClearBufferData is GL 4.3. The floor answer is to write the four-byte pattern from
    // the CPU: a fill is a transfer, not a draw, so keeping it available is worth the copy.
    const uint64_t bufferSize = target->getSize();
    const uint64_t end =
        (fill.size == 0) ? bufferSize : std::min<uint64_t>(bufferSize, fill.offset + fill.size);
    if (fill.offset >= end) {
        return;
    }
    const uint64_t total = end - fill.offset;

    constexpr uint64_t kChunkBytes = 256 * 1024;
    std::vector<uint8_t> chunk(static_cast<std::size_t>(std::min(total, kChunkBytes)));
    for (std::size_t index = 0; index + sizeof(uint32_t) <= chunk.size(); index += sizeof(uint32_t)) {
        std::memcpy(chunk.data() + index, &fill.value, sizeof(uint32_t));
    }
    for (std::size_t index = (chunk.size() / sizeof(uint32_t)) * sizeof(uint32_t); index < chunk.size(); ++index) {
        chunk[index] = static_cast<uint8_t>(fill.value & 0xFFu);
    }

    const GLenum targetBinding = target->glTarget();
    GLint        previous      = 0;
    glGetIntegerv(targetBinding == GL_ELEMENT_ARRAY_BUFFER ? GL_ELEMENT_ARRAY_BUFFER_BINDING : GL_ARRAY_BUFFER_BINDING,
                  &previous);
    glBindBuffer(targetBinding, target->glHandle());
    uint64_t written = 0;
    while (written < total) {
        const auto amount = static_cast<GLsizeiptr>(std::min<uint64_t>(total - written, chunk.size()));
        glBufferSubData(targetBinding, static_cast<GLintptr>(fill.offset + written), amount, chunk.data());
        written += static_cast<uint64_t>(amount);
    }
    glBindBuffer(targetBinding, static_cast<GLuint>(previous));
}

void GLCommandSink::applyBufferMemoryBarrier(const CommandBufferBarrier&)
{
    // GL orders reads and writes of an object against each other on its own, and the
    // buffers this backend creates are coherent at the transfer point (FG-802). Registered
    // so the absence is a decision with a name, not a silent success.
    gl::reportUnimplemented("bufferMemoryBarrier (GL orders transfers itself)");
}

void GLCommandSink::applyUnsupported(const Command& command)
{
    YA_CORE_ERROR("GLCommandSink: command op {} has no replay in this backend", static_cast<int>(command.op));
    refuseCommand(std::format("command op {}", static_cast<int>(command.op)));
}

} // namespace ya
