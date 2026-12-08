#pragma once

#include "RHI/Core/CommandBuffer.h"

#include "GLFrameBuffer.h"
#include "GLState.h"

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace ya
{

struct GLRender;
struct GLGraphicsPipeline;

/// GL's ICommandSink.
///
/// It owns no GL state: the program, VAO, bound buffers, viewport and scissor are
/// properties of the one context, so they live in the device's GLState and this object
/// only replays a recorded stream into them. Two command buffers sharing this sink is
/// therefore not a gap in isolation -- it is the truth: GL has no per-buffer command
/// state to keep.
///
/// What it does own is the RHI's OWN state for the stream it is replaying: which
/// pipeline is current, which descriptor sets are bound, and the pass's framebuffer.
/// Those are command-stream facts (a bind the caller recorded), not GL state, and they
/// are reset with the stream.
class YA_RHI_GL_API GLCommandSink final : public ICommandSink
{
  public:
    explicit GLCommandSink(GLRender& render);
    ~GLCommandSink() override = default;

    GLCommandSink(const GLCommandSink&)            = delete;
    GLCommandSink& operator=(const GLCommandSink&) = delete;

    // ICommandSink
    void                execute(const CommandStream& stream) override;
    /// The command this stream could not replay, if any: what the recording layer reports once
    /// before it stops accepting commands (see CommandBuffer::refused). Left empty when the whole
    /// stream replayed.
    [[nodiscard]] std::string_view lastRefusal() const override { return _refusal; }

    /// What the replay did with the draws of the stream it just finished. `recorded` is the side
    /// RenderCounters also counts, `issued` means a GL draw call actually happened, and `refused`
    /// means the draw was dropped for a named reason: a blank frame cannot tell the three apart.
    struct DrawCensus
    {
        uint32_t recorded = 0;
        uint32_t issued   = 0;
        uint32_t refused  = 0;
    };
    /// Everything the census needs in one place: the helpers that move it live in the .cpp as free
    /// functions, so they stay out of this class's exported surface.
    struct CensusState
    {
        DrawCensus       counters;
        std::string                   refusalNames;
        std::vector<std::string_view> labels;
        bool             passDrawLogged   = false;
        /// The pass being replayed, as one line: what it declares and how much it issues. A
        /// command-buffer total cannot say which pass writes the image a capture reads.
        std::string      passLabel;
        std::string      passLine;
        uint32_t         passDraws = 0;
        bool             inPass    = false;
        /// Overlapping passes seen by this sink: a stream that starts one inside another would
        /// otherwise print the inner pass's numbers under the outer pass's name.
        uint32_t overlaps = 0;
        uint32_t         unlabelledDraws  = 0;
        bool             unlabelledWarned = false;
    };
    [[nodiscard]] const DrawCensus& drawCensus() const { return _census.counters; }
    [[nodiscard]] std::string_view  drawCensusRefusals() const { return _census.refusalNames; }
    /// The instance that printed a census line: two sinks recording one frame must not be confused.
    [[nodiscard]] uint32_t sinkInstance() const { return _instance; }
    /// Draws this stream recorded with no pass label: counted and warned about, never attributed to
    /// whichever pass happened to precede them.
    [[nodiscard]] uint32_t unlabelledDraws() const { return _census.unlabelledDraws; }
    [[nodiscard]] uint32_t overlappingPasses() const { return _census.overlaps; }
    void                flush() override;
    CommandBufferHandle getHandle() const override;
    bool                begin(bool oneTimeSubmit) override;
    bool                end() override;
    void                reset() override;
    bool                generateMipmaps(IImage* image, EImageLayout::T baseLevelLayout,
                                        EImageLayout::T finalLayout, EMipGenerationMode mode) override;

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
    /// Records, by name, the first command this stream could not replay. The message at the point of
    /// refusal stays there: this is what the recording layer reports, not a second log line.
    void refuseCommand(std::string_view commandName);
    /// Applies the attribute pointers that belong to the current program and the
    /// currently bound vertex buffers. GL 4.1 has no glBindVertexBuffer, so the
    /// binding points are materialised here instead of at bind time.
    void ensureVertexLayout();

    GLRender&                        _render;
    GLState&                         _state;
    GLGraphicsPipeline*              _pipeline = nullptr;
    /// The sets the replay has bound so far, indexed by set number (see firstSet on
    /// CommandDescriptorBinding). A bind of set 1 must not forget set 0: GL's binding
    /// points are context state, and the pipeline's table names both.
    std::vector<DescriptorSetHandle> _descriptorSets;
    /// The framebuffer of the pass being replayed, borrowed from the device's cache: a
    /// pass IS a framebuffer in GL, and the same attachments are the same framebuffer
    /// next frame, so the sink must not create one per pass. Non-owning.
    GLFrameBuffer*                   _passFramebuffer = nullptr;
    /// Height of the pass target: RHI scissors have a top-left origin, GL's glScissor a bottom-left one.
    int32_t                          _passHeight = 0;
    bool                             _layoutDirty = true;
    float                            _viewportSign = 1.0f;
    bool                             _viewportSignDirty = true;
    /// The first command of the last execute() this sink could not replay; empty when it replayed
    /// all of it. Reset per execute(), so one report belongs to one stream.
    std::string                      _refusal;
    const uint32_t   _instance;
    /// Per-stream draw census; begin() resets it so one buffer reports one stream.
    CensusState _census;
    /// GLES has no glPolygonMode; report the first non-fill request once per sink.
    bool        _warnedPolygonMode = false;
};

} // namespace ya
