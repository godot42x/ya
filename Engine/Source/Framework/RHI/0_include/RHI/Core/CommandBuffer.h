#pragma once

#include "Core/Common/RetainedResource.h"
#include "RHI/Core/CommandStream.h"
#include "RHI/Core/DescriptorSet.h"
#include "RHI/Core/MipGeneration.h"
#include "RHI/Core/Pipeline.h"

#include <cstdlib>
#include <memory>
#include <string_view>
#include <utility>
#include <vector>

// CommandBuffer: the single external concept for recording GPU commands.
//
// Callers keep writing cmd->draw(...), cmd->setViewport(...) -- there is exactly one buffer type in
// the engine, regardless of backend, and it has NO virtual function on the command path: recording
// is an inline push into a CommandStream, and the backend appears only at injection time through
// ICommandSink, once per flush. See .agents/plan/opengl-backend/plan.md.
//
// Contract:
//   * flush is the visibility boundary. Everything recorded before executeAll()/end() has been
//     injected when it returns, so a readback, a copy that follows or a mip generation observes it.
//   * every RHI command is recorded, copies and layout transitions included: "immediate" is not a
//     second implementation, it is a flush granularity (YA_CMDBUF_FLUSH=frame|pass|command).
//   * generateMipmaps is the one operation that flushes first, because it reads the base level the
//     uploads before it produced. That exception is stated here and nowhere else.
//   * resources referenced by a recorded command must live until the flush (or until frame end when
//     the whole frame is one flush); the retire list below is where a caller stages them.

namespace ya
{

/// How often recorded work is injected. This is the only "mode" the command path has: the recorded
/// commands are identical in all three, so the choice is a measurement and a call-site decision,
/// never a second implementation. Resolved once per buffer from YA_CMDBUF_FLUSH.
enum class ECommandFlushPolicy : uint8_t
{
    /// One injection per frame (or per explicit executeAll()/end()). The default.
    PerFrame = 0,
    /// Inject at every rendering-scope close: state changes land in pass-sized batches.
    PerPass,
    /// Inject after every command: the classic immediate backend, expressed as a granularity.
    PerCommand,
};

inline ECommandFlushPolicy commandFlushPolicyFromEnvironment()
{
    const char* value = std::getenv("YA_CMDBUF_FLUSH");
    if (value == nullptr) {
        return ECommandFlushPolicy::PerFrame;
    }
    const std::string_view text{value};
    if (text == "command") {
        return ECommandFlushPolicy::PerCommand;
    }
    if (text == "pass") {
        return ECommandFlushPolicy::PerPass;
    }
    return ECommandFlushPolicy::PerFrame;
}

/// The backend boundary. No per-command work is here: a sink receives whole streams through
/// execute() and replays them with its own static dispatch. The virtuals below are the flush, the
/// native buffer lifecycle and mip generation -- a handful of calls per frame, never per command.
struct ICommandSink
{
    virtual ~ICommandSink() = default;

    /// Injects the stream once, in record order.
    virtual void execute(const CommandStream& stream) = 0;
    /// What c execute() could not replay, by name, or empty when it replayed everything. The
    /// recording layer reports it once and stops accepting commands for the rest of the recording
    /// (see c CommandBuffer::refused). A backend whose replay cannot refuse leaves this empty.
    [[nodiscard]] virtual std::string_view lastRefusal() const { return {}; }
    /// Completes whatever the backend still owes for the injected work (submit, state restore).
    virtual void flush() = 0;
    [[nodiscard]] virtual CommandBufferHandle getHandle() const = 0;

    /// Native command buffer lifecycle: begin() prepares backend state, end() finishes the work the
    /// stream injected, reset() returns the buffer to its initial state.
    virtual bool begin(bool oneTimeSubmit) = 0;
    virtual bool end()                    = 0;
    virtual void reset()                  = 0;

    /// Reads the base level, so CommandBuffer flushes before calling this. `mode` names the exact
    /// reduction (see MipGeneration.h); a mode the backend cannot produce is refused by name, never
    /// silently replaced by a driver default.
    virtual bool generateMipmaps(IImage* image, EImageLayout::T baseLevelLayout, EImageLayout::T finalLayout,
                                 EMipGenerationMode mode) = 0;
};

/**
 * @brief Records commands and injects them through a sink.
 *
 * Every RHI command is recordable: the hot ones keep their payload inline, the cold ones (a
 * rendering scope, a descriptor bind, a copy, a transition) index a side table in the stream.
 * The class is final on purpose: the only extension point of the command path is ICommandSink, and
 * a backend forks there. A subclass of this facade would look like a second extension point while
 * having no virtual destructor, so deriving from it is not offered at all.
 */
class CommandBuffer final
{
  public:
    explicit CommandBuffer(ICommandSink& sink)
        : _sink(&sink), _flushPolicy(commandFlushPolicyFromEnvironment())
    {
    }
    explicit CommandBuffer(std::unique_ptr<ICommandSink> sink)
        : _sink(sink.get()), _ownedSink(std::move(sink)), _flushPolicy(commandFlushPolicyFromEnvironment())
    {
    }

    ~CommandBuffer() = default;

    CommandBuffer(const CommandBuffer&)            = delete;
    CommandBuffer& operator=(const CommandBuffer&) = delete;
    CommandBuffer(CommandBuffer&&)                 = delete;
    CommandBuffer& operator=(CommandBuffer&&)      = delete;

    void                              setFlushPolicy(ECommandFlushPolicy policy) { _flushPolicy = policy; }
    [[nodiscard]] ECommandFlushPolicy        flushPolicy() const { return _flushPolicy; }

    // --- hot commands: inline push ---------------------------------------------------------
    void bindPipeline(IGraphicsPipeline* pipeline)
    {
        _stream.bindPipeline(pipeline);
        settle();
    }
    void bindComputePipeline(IComputePipeline* pipeline)
    {
        _stream.bindComputePipeline(pipeline);
        settle();
    }
    void bindVertexBuffer(uint32_t binding, const IBuffer* buffer, uint64_t offset = 0)
    {
        _stream.bindVertexBuffer(binding, buffer, offset);
        settle();
    }
    void bindIndexBuffer(IBuffer* buffer, uint64_t offset = 0, bool use16BitIndices = false)
    {
        _stream.bindIndexBuffer(buffer, offset, use16BitIndices);
        settle();
    }
    void draw(uint32_t vertexCount, uint32_t instanceCount = 1, uint32_t firstVertex = 0,
              uint32_t firstInstance = 0)
    {
        _stream.draw(vertexCount, instanceCount, firstVertex, firstInstance);
        settle();
    }
    void drawIndexed(uint32_t indexCount, uint32_t instanceCount = 1, uint32_t firstIndex = 0,
                     int32_t vertexOffset = 0, uint32_t firstInstance = 0)
    {
        _stream.drawIndexed(indexCount, instanceCount, firstIndex, vertexOffset, firstInstance);
        settle();
    }
    void setViewport(float x, float y, float width, float height, float minDepth = 0.0f, float maxDepth = 1.0f)
    {
        _stream.setViewport(x, y, width, height, minDepth, maxDepth);
        settle();
    }
    void setScissor(int32_t x, int32_t y, uint32_t width, uint32_t height)
    {
        _stream.setScissor(x, y, width, height);
        settle();
    }
    void setCullMode(ECullMode::T cullMode)
    {
        _stream.setCullMode(static_cast<uint32_t>(cullMode));
        settle();
    }
    void setPolygonMode(EPolygonMode::T polygonMode)
    {
        _stream.setPolygonMode(static_cast<uint32_t>(polygonMode));
        settle();
    }
    void setDepthBias(float constantFactor, float clamp, float slopeFactor)
    {
        _stream.setDepthBias(constantFactor, clamp, slopeFactor);
        settle();
    }
    void pushConstants(IPipelineLayout* pipelineLayout, EShaderStage::T stages, uint32_t offset, uint32_t size,
                       const void* data)
    {
        _stream.pushConstants(pipelineLayout, static_cast<uint32_t>(stages), offset, data, size);
        settle();
    }
    void debugBeginLabel(const char* labelName, const float* colorRGBA = nullptr)
    {
        _stream.debugBeginLabel(labelName, colorRGBA);
        settle();
    }
    void debugEndLabel()
    {
        _stream.debugEndLabel();
        settle();
    }

    // --- cold commands: payload in the stream's side tables -------------------------------
    void beginRendering(const RenderingInfo& info)
    {
        _stream.beginRendering(info);
        settle();
    }
    void endRendering(const RenderingInfo& info = {})
    {
        _stream.endRendering(info);
        settlePass();
    }
    void bindDescriptorSets(IPipelineLayout* pipelineLayout, uint32_t firstSet,
                            const std::vector<DescriptorSetHandle>& descriptorSets,
                            const std::vector<uint32_t>&            dynamicOffsets = {})
    {
        _stream.bindDescriptorSets(pipelineLayout, firstSet, descriptorSets, dynamicOffsets,
                                   ECommandBindPoint::Graphics);
        settle();
    }
    void bindComputeDescriptorSets(IPipelineLayout* pipelineLayout, uint32_t firstSet,
                                   const std::vector<DescriptorSetHandle>& descriptorSets,
                                   const std::vector<uint32_t>&            dynamicOffsets = {})
    {
        _stream.bindDescriptorSets(pipelineLayout, firstSet, descriptorSets, dynamicOffsets,
                                   ECommandBindPoint::Compute);
        settle();
    }
    void dispatch(uint32_t groupCountX, uint32_t groupCountY, uint32_t groupCountZ)
    {
        _stream.dispatch(groupCountX, groupCountY, groupCountZ);
        settle();
    }
    void dispatchIndirect(IBuffer* buffer, uint64_t offset = 0)
    {
        _stream.dispatchIndirect(buffer, offset);
        settle();
    }
    void drawIndirect(IBuffer* buffer, uint64_t offset, uint32_t drawCount, uint32_t stride)
    {
        _stream.drawIndirect(buffer, offset, drawCount, stride);
        settle();
    }
    void drawIndexedIndirect(IBuffer* buffer, uint64_t offset, uint32_t drawCount, uint32_t stride)
    {
        _stream.drawIndexedIndirect(buffer, offset, drawCount, stride);
        settle();
    }
    void drawIndexedIndirectCount(IBuffer* drawBuffer, uint64_t drawOffset, IBuffer* countBuffer,
                                  uint64_t countOffset, uint32_t maxDrawCount, uint32_t stride)
    {
        _stream.drawIndexedIndirectCount(drawBuffer, drawOffset, countBuffer, countOffset, maxDrawCount, stride);
        settle();
    }
    void copyBuffer(IBuffer* src, IBuffer* dst, uint64_t size, uint64_t srcOffset = 0, uint64_t dstOffset = 0)
    {
        _stream.copyBuffer(src, dst, size, srcOffset, dstOffset);
        settle();
    }
    void copyImage(IImage* srcImage, EImageLayout::T srcImageLayout, IImage* dstImage,
                   EImageLayout::T dstImageLayout, const std::vector<ImageCopy>& regions)
    {
        _stream.copyImage(srcImage, srcImageLayout, dstImage, dstImageLayout, regions);
        settle();
    }
    void copyBufferToImage(IBuffer* srcBuffer, IImage* dstImage, EImageLayout::T dstImageLayout,
                           const std::vector<BufferImageCopy>& regions)
    {
        _stream.copyBufferToImage(srcBuffer, dstImage, dstImageLayout, regions);
        settle();
    }
    void copyImageToBuffer(IImage* srcImage, EImageLayout::T srcImageLayout, IBuffer* dstBuffer,
                           const std::vector<BufferImageCopy>& regions)
    {
        _stream.copyImageToBuffer(srcImage, srcImageLayout, dstBuffer, regions);
        settle();
    }
    void transitionImageLayout(IImage* image, EImageLayout::T oldLayout, EImageLayout::T newLayout,
                               const ImageSubresourceRange* subresourceRange = nullptr)
    {
        _stream.transitionImageLayout(image, oldLayout, newLayout, subresourceRange, false);
        settle();
    }
    void transitionImageLayoutAuto(IImage* image, EImageLayout::T newLayout,
                                   const ImageSubresourceRange* subresourceRange = nullptr)
    {
        _stream.transitionImageLayout(image, EImageLayout::Undefined, newLayout, subresourceRange, true);
        settle();
    }
    void fillBuffer(IBuffer* buffer, uint64_t offset, uint64_t size, uint32_t value)
    {
        _stream.fillBuffer(buffer, offset, size, value);
        settle();
    }
    void bufferMemoryBarrier(IBuffer* buffer, EPipelineStage::T srcStage, EPipelineStage::T dstStage,
                             EResourceAccess::T srcAccess, EResourceAccess::T dstAccess, uint64_t offset = 0,
                             uint64_t size = 0)
    {
        _stream.bufferMemoryBarrier(buffer, srcStage, dstStage, srcAccess, dstAccess, offset, size);
        settle();
    }
    void beginGpuPass(const char* passName)
    {
        _stream.beginGpuPass(passName);
        settle();
    }
    void endGpuPass()
    {
        _stream.endGpuPass();
        settlePass();
    }

    /// The one immediate operation: it reads the base level, so what was recorded must land first.
    /// `mode` is required: there is no default reduction, because a default here is exactly how the
    /// two backends came to disagree.
    bool generateMipmaps(IImage* image, EImageLayout::T baseLevelLayout, EImageLayout::T finalLayout,
                         EMipGenerationMode mode)
    {
        if (!executeAll()) {
            return false;
        }
        return _sink->generateMipmaps(image, baseLevelLayout, finalLayout, mode);
    }

    /// Injection point. This is the only polymorphic call in the whole command path.
    ///
    /// A backend that refused a command ends this recording: the refusal is reported by name once,
    /// and everything recorded from here on is dropped instead of injected into a frame that is
    /// already wrong. The answer is false from then on, so a caller that checks its recording learns
    /// about it instead of reading a picture that silently lost work.
    bool executeAll()
    {
        if (_refused) {
            return false;
        }
        if (_stream.empty()) {
            return true;
        }
        _sink->execute(_stream);
        _sink->flush();
        const std::string_view refusal = _sink->lastRefusal();
        if (!refusal.empty()) {
            _refused   = true;
            _refusal   = refusal;
            _stream.clear();
            _stream.stopAccepting();
            YA_CORE_ERROR("CommandBuffer: the backend refused '{}'; the rest of this recording is dropped",
                          _refusal);
            return false;
        }
        _stream.clear();
        return true;
    }

    /// Whether a backend refused a command in this recording, and which one. A refused recording
    /// stays refused until the next begin(): replaying further commands into it cannot repair it.
    [[nodiscard]] bool             refused() const { return _refused; }
    [[nodiscard]] std::string_view refusal() const { return _refusal; }

    // --- lifecycle -------------------------------------------------------------------------
    bool begin(bool oneTimeSubmit = false)
    {
        if (!_sink->begin(oneTimeSubmit)) {
            return false;
        }
        // The retire list is released at the next begin(), which is always at or after the flush
        // that consumed the previous recording -- the same lifetime the virtual model had.
        _stream.clear();
        // A refusal belongs to the recording that met it; the next recording starts clean.
        _stream.startAccepting();
        _refused = false;
        _refusal.clear();
        retiredResources.clear();
        _recording = true;
        return true;
    }
    bool end()
    {
        if (!_recording) {
            return false;
        }
        // The flush is the visibility boundary: everything recorded is injected before the backend
        // is asked to finish, so whatever the host observes from here sees it.
        const bool executed = executeAll();
        // The backend still finishes what it already has: a refused stream is a wrong frame, not a
        // reason to leave its pass state open. Only the answer is withheld.
        const bool finished = _sink->end();
        _recording          = false;
        return executed && finished;
    }
    void reset()
    {
        _stream.clear();
        _stream.startAccepting();
        _refused = false;
        _refusal = {};
        retiredResources.clear();
        _recording = false;
        _sink->reset();
    }

    void clearRetiredResources() { retiredResources.clear(); }

    /// Stages a resource that a recorded command references, so it outlives the flush that reads it.
    template <typename T>
    void retireResource(std::shared_ptr<T> resource, std::string_view tag = {})
    {
        if (resource) {
            retiredResources.emplace_back(std::move(resource), tag);
        }
    }
    void retireResource(RetainedResource resource)
    {
        if (resource) {
            retiredResources.push_back(std::move(resource));
        }
    }
    void retireResources(const std::vector<RetainedResource>& resources)
    {
        retiredResources.insert(retiredResources.end(), resources.begin(), resources.end());
    }

    [[nodiscard]] CommandBufferHandle getHandle() const { return _sink->getHandle(); }
    [[nodiscard]] CommandBufferHandle getTypedHandle() const { return _sink->getHandle(); }
    template <class T>
    [[nodiscard]] T getHandleAs() const
    {
        return getHandle().as<T>();
    }
    [[nodiscard]] bool        isRecording() const { return _recording; }
    [[nodiscard]] std::size_t pendingCommands() const { return _stream.size(); }
    [[nodiscard]] const CommandStream& stream() const { return _stream; }

    /// Resources referenced by recorded commands, staged until the recording is flushed and
    /// completed. Public because a caller that hands a bundle to another owner reads or moves it
    /// (OffscreenJob), and because the retire lifetime is part of the contract.
    std::vector<RetainedResource> retiredResources;

    struct LabelScope
    {
        CommandBuffer* cmdBuf;
        LabelScope(CommandBuffer* buffer, const char* label, const float* color = nullptr) : cmdBuf(buffer)
        {
            cmdBuf->debugBeginLabel(label, color);
        }
        LabelScope(const LabelScope&)            = delete;
        LabelScope& operator=(const LabelScope&) = delete;
        ~LabelScope() { cmdBuf->debugEndLabel(); }
    };

  private:
    /// Per-command granularity: inject what was just recorded. One predictable branch, and only
    /// while the caller asked for that granularity.
    void settle()
    {
        if (_flushPolicy == ECommandFlushPolicy::PerCommand) {
            executeAll();
        }
    }
    /// Per-pass granularity: a rendering-scope (or GPU-pass bracket) close is the batch boundary.
    void settlePass()
    {
        if (_flushPolicy != ECommandFlushPolicy::PerFrame) {
            executeAll();
        }
    }

    ICommandSink*                 _sink = nullptr;
    std::unique_ptr<ICommandSink> _ownedSink;
    CommandStream                 _stream;
    ECommandFlushPolicy           _flushPolicy = ECommandFlushPolicy::PerFrame;
    bool                          _recording   = false;
    /// Set when a backend refused a command in this recording: the rest of it is dropped, and the
    /// name is kept so the report says what the backend could not replay.
    bool                          _refused   = false;
    std::string                   _refusal;
};

} // namespace ya
