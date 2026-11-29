#pragma once

#include "RHI/Core/CommandBuffer.h"

#include "GLFrameBuffer.h"
#include "GLState.h"

#include <cstdint>
#include <memory>

namespace ya
{

struct GLRender;
struct GLGraphicsPipeline;

/// GL's ICommandSink.
///
/// It owns no state: the program, VAO, bound buffers, viewport and scissor are
/// properties of the one GL context, so they live in the device's GLState and
/// this object only replays a recorded stream into them. Two command buffers
/// sharing this sink is therefore not a leak of isolation -- it is the truth:
/// GL has no per-buffer command state to keep.
class YA_RHI_BACKEND_API GLCommandSink final : public ICommandSink
{
  public:
    explicit GLCommandSink(GLRender& render);
    ~GLCommandSink() override = default;

    GLCommandSink(const GLCommandSink&)            = delete;
    GLCommandSink& operator=(const GLCommandSink&) = delete;

    // ICommandSink
    void                execute(const CommandStream& stream) override;
    void                flush() override;
    CommandBufferHandle getHandle() const override;
    bool                begin(bool oneTimeSubmit) override;
    bool                end() override;
    void                reset() override;
    bool                generateMipmaps(IImage* image, EImageLayout::T baseLevelLayout,
                                        EImageLayout::T finalLayout) override;

    // --- replay targets (called by replayCommands, in record order) ---------------------
    void applyBindPipeline(IGraphicsPipeline* pipeline);
    void applyBindComputePipeline(IComputePipeline* pipeline);
    void applyBindVertexBuffer(uint32_t binding, const IBuffer* buffer, uint64_t offset);
    void applyBindIndexBuffer(IBuffer* buffer, uint64_t offset, bool use16BitIndices);
    void applyDraw(uint32_t vertexCount, uint32_t instanceCount, uint32_t firstVertex, uint32_t firstInstance);
    void applyDrawIndexed(uint32_t indexCount, uint32_t instanceCount, uint32_t firstIndex, int32_t vertexOffset,
                          uint32_t firstInstance);
    void applyDrawIndirect(IBuffer* buffer, uint64_t offset, uint32_t drawCount, uint32_t stride);
    void applyDrawIndexedIndirect(IBuffer* buffer, uint64_t offset, uint32_t drawCount, uint32_t stride);
    void applyDrawIndexedIndirectCount(const CommandIndirectCount& info);
    void applySetViewport(float x, float y, float width, float height, float minDepth, float maxDepth);
    void applySetScissor(int32_t x, int32_t y, uint32_t width, uint32_t height);
    void applySetCullMode(ECullMode::T cullMode);
    void applySetPolygonMode(EPolygonMode::T polygonMode);
    void applySetDepthBias(float constantFactor, float clamp, float slopeFactor);
    void applyPushConstants(IPipelineLayout* pipelineLayout, EShaderStage::T stages, uint32_t offset, uint32_t size,
                            const void* data);
    void applyDebugBeginLabel(const char* labelName, const float* colorRGBA);
    void applyDebugEndLabel();
    void applyBeginRendering(const RenderingInfo& info);
    void applyEndRendering(const RenderingInfo& info);
    void applyBindDescriptorSets(const CommandDescriptorBinding& binding);
    void applyDispatch(uint32_t groupCountX, uint32_t groupCountY, uint32_t groupCountZ);
    void applyDispatchIndirect(IBuffer* buffer, uint64_t offset);
    void applyCopyBuffer(const CommandBufferCopy& copy);
    void applyCopyImage(const CommandImageCopy& copy);
    void applyCopyBufferToImage(const CommandBufferImageCopy& copy);
    void applyCopyImageToBuffer(const CommandImageBufferCopy& copy);
    void applyTransitionImageLayout(const CommandImageTransition& transition);
    void applyFillBuffer(const CommandFillBuffer& fill);
    void applyBufferMemoryBarrier(const CommandBufferBarrier& barrier);
    void applyBeginGpuPass(const char* passName);
    void applyEndGpuPass();
    void applyUnsupported(const Command& command);

  private:
    /// Applies the attribute pointers that belong to the current program and the
    /// currently bound vertex buffers. GL 4.1 has no glBindVertexBuffer, so the
    /// binding points are materialised here instead of at bind time.
    void ensureVertexLayout();
    void reportUnsupported(const char* what);

    GLRender&           _render;
    GLState&            _state;
    GLGraphicsPipeline* _pipeline = nullptr;
    /// The framebuffer of the pass being replayed. A pass IS a framebuffer in GL, so
    /// one is created per begin/end pair through the only object that creates FBOs.
    std::unique_ptr<GLFrameBuffer> _passFramebuffer;
    bool                           _layoutDirty         = true;
    uint64_t                       _reportedUnsupported = 0;
};

} // namespace ya
