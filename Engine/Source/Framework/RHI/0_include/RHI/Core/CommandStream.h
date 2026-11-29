#pragma once

// Backend-agnostic command recording: a fixed-stride POD command array plus side tables for
// payloads that do not fit inline, and a linear replay that a backend's sink receives once per
// flush. See .agent/plan/opengl-backend/plan.md for the constraints this shape exists to keep:
//
//   * recording must not be polymorphic -- a frame holds tens of thousands of commands, so a
//     virtual call or a variant boxing per command is the cost this removes;
//   * one Command is a 32-byte POD; replay walks a flat array with a predictable stride;
//   * payloads that cannot fit in 24 bytes (push-constant bytes, label strings, rendering scopes,
//     descriptor binds, copies, transitions, barriers) live in side tables addressed by index;
//     the side tables keep their entries across clear() and are reused in place, so a steady-state
//     frame with the same command mix allocates nothing;
//   * the only polymorphism is at injection time, once per flush, through a sink.

#include "RHI/Core/DescriptorSet.h"
#include "RHI/RenderDefines.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string>
#include <vector>

namespace ya
{

struct IGraphicsPipeline;
struct IComputePipeline;
struct IBuffer;
struct IImage;
struct IPipelineLayout;

/// Which bind point a descriptor-set bind targets. A value, so the payload stays inline; the
/// graphics and compute binds differ only in this and in the native bind point the sink picks.
enum class ECommandBindPoint : uint32_t
{
    Graphics = 0,
    Compute,
};

enum class ECommandOp : uint8_t
{
    // Hot ops keep their whole payload inline: no side table, no allocation.
    BindPipeline = 0,
    BindComputePipeline,
    BindVertexBuffer,
    BindIndexBuffer,
    Draw,
    DrawIndexed,
    SetViewport,
    SetScissor,
    SetCullMode,
    SetPolygonMode,
    SetDepthBias,
    PushConstants,
    DebugBeginLabel,
    DebugEndLabel,
    // Cold ops address a side-table entry by index.
    BeginRendering,
    EndRendering,
    BindDescriptorSets,
    Dispatch,
    DispatchIndirect,
    DrawIndirect,
    DrawIndexedIndirect,
    DrawIndexedIndirectCount,
    CopyBuffer,
    CopyImage,
    CopyBufferToImage,
    CopyImageToBuffer,
    TransitionImageLayout,
    FillBuffer,
    BufferMemoryBarrier,
    BeginGpuPass,
    EndGpuPass,
};

/**
 * @brief One recorded command: a tag plus a 24-byte payload union.
 *
 * Field meaning per op (all share the 32-byte stride, so replay is a linear scan). Side-table
 * indices are uint32_t; each table is exposed by the accessor named after it.
 *
 *   BindPipeline             ptr = IGraphicsPipeline*
 *   BindComputePipeline      ptr = IComputePipeline*
 *   BindVertexBuffer         ptr = const IBuffer*, u64 = offset, i[4] = binding
 *   BindIndexBuffer          ptr = IBuffer*, u64 = offset, i[4] = use16BitIndices
 *   Draw                     i[0..3] = vertexCount, instanceCount, firstVertex, firstInstance
 *   DrawIndexed              i[0..4] = indexCount, instanceCount, firstIndex, vertexOffset,
 *                                      firstInstance
 *   SetViewport              f[0..5] = x, y, width, height, minDepth, maxDepth
 *   SetScissor               i[0..3] = x, y, width, height
 *   SetCullMode              i[0] = ECullMode
 *   SetPolygonMode           i[0] = EPolygonMode
 *   SetDepthBias             f[0..2] = constantFactor, clamp, slopeFactor
 *   PushConstants            ptr = IPipelineLayout*, i[2] = EShaderStage, i[3] = pushData offset,
 *                                      i[4] = size, i[5] = target offset
 *   DebugBeginLabel          i[0] = label index
 *   DebugEndLabel            unused
 *   BeginRendering           i[0] = renderingInfos index
 *   EndRendering             i[0] = renderingInfos index
 *   BindDescriptorSets       i[0] = descriptorBindings index
 *   Dispatch                 i[0..2] = groupCount x, y, z
 *   DispatchIndirect         ptr = IBuffer*, u64 = offset
 *   DrawIndirect             ptr = IBuffer*, u64 = offset, i[4] = drawCount, i[5] = stride
 *   DrawIndexedIndirect      ptr = IBuffer*, u64 = offset, i[4] = drawCount, i[5] = stride
 *   DrawIndexedIndirectCount i[0] = indirectCounts index
 *   CopyBuffer               i[0] = bufferCopies index
 *   CopyImage                i[0] = imageCopies index
 *   CopyBufferToImage        i[0] = bufferImageCopies index
 *   CopyImageToBuffer        i[0] = imageBufferCopies index
 *   TransitionImageLayout    i[0] = imageTransitions index
 *   FillBuffer               i[0] = fills index
 *   BufferMemoryBarrier      i[0] = bufferBarriers index
 *   BeginGpuPass             i[0] = label index
 *   EndGpuPass               unused
 */
struct Command
{
    ECommandOp op = ECommandOp::Draw;

    union Payload
    {
        uint32_t i[6];
        float    f[6];
        struct
        {
            const void* ptr;
            uint64_t    u64;
        } ref;

        Payload() : i{}
        {
        }
    } payload;
};
static_assert(sizeof(Command) == 32, "one command must stay a 32-byte POD for a linear replay");

/// A descriptor-set bind: the sets and their dynamic offsets travel together because a graphics
/// bind and a compute bind differ only in the bind point.
struct CommandDescriptorBinding
{
    IPipelineLayout*                 layout    = nullptr;
    uint32_t                         firstSet  = 0;
    ECommandBindPoint                bindPoint = ECommandBindPoint::Graphics;
    std::vector<DescriptorSetHandle> sets;
    std::vector<uint32_t>            offsets;
};

struct CommandBufferCopy
{
    IBuffer* src       = nullptr;
    IBuffer* dst       = nullptr;
    uint64_t size      = 0;
    uint64_t srcOffset = 0;
    uint64_t dstOffset = 0;
};

struct CommandImageCopy
{
    IImage*                src       = nullptr;
    IImage*                dst       = nullptr;
    EImageLayout::T        srcLayout = EImageLayout::Undefined;
    EImageLayout::T        dstLayout = EImageLayout::Undefined;
    std::vector<ImageCopy> regions;
};

struct CommandBufferImageCopy
{
    IBuffer*                     buffer  = nullptr;
    IImage*                      image   = nullptr;
    EImageLayout::T              layout  = EImageLayout::Undefined;
    std::vector<BufferImageCopy> regions;
};

struct CommandImageBufferCopy
{
    IImage*                      image  = nullptr;
    IBuffer*                     buffer = nullptr;
    EImageLayout::T              layout = EImageLayout::Undefined;
    std::vector<BufferImageCopy> regions;
};

struct CommandImageTransition
{
    IImage*               image     = nullptr;
    EImageLayout::T       oldLayout = EImageLayout::Undefined;
    EImageLayout::T       newLayout = EImageLayout::Undefined;
    /// True for transitionImageLayoutAuto: the caller states the destination only and the backend
    /// resolves the source from its own tracking.
    bool                  bAutoResolve = false;
    bool                  bHasRange    = false;
    ImageSubresourceRange range;
};

struct CommandFillBuffer
{
    IBuffer* buffer = nullptr;
    uint64_t offset = 0;
    uint64_t size   = 0;
    uint32_t value  = 0;
};

struct CommandBufferBarrier
{
    IBuffer*           buffer    = nullptr;
    EPipelineStage::T  srcStage  = EPipelineStage::None;
    EPipelineStage::T  dstStage  = EPipelineStage::None;
    EResourceAccess::T srcAccess = EResourceAccess::None;
    EResourceAccess::T dstAccess = EResourceAccess::None;
    uint64_t           offset    = 0;
    uint64_t           size      = 0;
};

/// A debug/pass label with its optional colour. The colour is part of the recording: the sink
/// must replay the same label scope the caller opened, colour included.
struct CommandLabel
{
    std::string          name;
    std::array<float, 4> color{};
    bool                 bHasColor = false;
};

struct CommandIndirectCount
{
    IBuffer* drawBuffer   = nullptr;
    uint64_t drawOffset   = 0;
    IBuffer* countBuffer  = nullptr;
    uint64_t countOffset  = 0;
    uint32_t maxDrawCount = 0;
    uint32_t stride       = 0;
};

/// A side table whose entries are REUSED across clear(): a warm frame of the same shape rewrites
/// existing entries (assign keeps each payload vector's capacity) instead of destroying and
/// reallocating them. That is what makes "a steady-state frame allocates nothing" true for cold
/// commands too, not just for the inline ones.
template <typename T>
class CommandTable
{
  public:
    T& acquire()
    {
        if (_used == _items.size()) {
            _items.emplace_back();
        }
        return _items[_used++];
    }

    void clear() { _used = 0; }

    [[nodiscard]] std::size_t size() const { return _used; }
    [[nodiscard]] bool        empty() const { return _used == 0; }
    [[nodiscard]] std::size_t capacity() const { return _items.capacity(); }
    const T& operator[](std::size_t index) const { return _items[index]; }
    [[nodiscard]] std::span<const T> entries() const { return {_items.data(), _used}; }

  private:
    std::vector<T> _items;
    std::size_t    _used = 0;
};

/// Storage the recorder holds, in entries/bytes. Taken at one point in time so a caller (or the
/// zero-allocation gate) can verify that a warm frame did not have to grow any of it.
struct FCommandStreamCapacity
{
    std::size_t commands        = 0;
    std::size_t pushDataBytes   = 0;
    std::size_t labels          = 0;
    std::size_t labelStrings    = 0;
    std::size_t renderingInfos  = 0;
    std::size_t descriptorBinds = 0;
    std::size_t bufferCopies    = 0;
    std::size_t imageCopies     = 0;
    std::size_t copyRegions     = 0;
    std::size_t transitions     = 0;
    std::size_t fills           = 0;
    std::size_t barriers        = 0;
    std::size_t indirectCounts  = 0;

    [[nodiscard]] bool operator==(const FCommandStreamCapacity&) const = default;
};

/**
 * @brief The recorder: backend-agnostic, one fixed-stride array plus reused side tables.
 *
 * INLINE-ONLY on purpose. Every push is a few stores into the command array; replay is a switch in
 * CommandStream.h. A caller that wants to record tens of thousands of commands per frame pays no
 * virtual call per command -- the backend appears once per flush, in CommandBuffer.
 */
class CommandStream
{
  public:
    void reserve(std::size_t commands) { _commands.reserve(commands); }

    void clear()
    {
        _commandCount = 0;
        _pushBytes    = 0;
        _labels.clear();
        _renderingInfos.clear();
        _descriptorBindings.clear();
        _bufferCopies.clear();
        _imageCopies.clear();
        _bufferImageCopies.clear();
        _imageBufferCopies.clear();
        _imageTransitions.clear();
        _fills.clear();
        _barriers.clear();
        _indirectCounts.clear();
    }

    [[nodiscard]] std::span<const Command> commands() const { return {_commands.data(), _commandCount}; }
    [[nodiscard]] std::size_t              size() const { return _commandCount; }
    [[nodiscard]] bool                     empty() const { return _commandCount == 0; }

    /// The backend refused a command while replaying this stream, so this recording is over: nothing
    /// recorded from here on is replayed either. A frame with a hole is already wrong, and injecting
    /// the rest of it only moves the break further from its cause. c CommandBuffer owns when a
    /// stream starts accepting again (begin()); c clear() deliberately does not.
    void stopAccepting() { _accepting = false; }
    void startAccepting() { _accepting = true; }
    [[nodiscard]] bool accepting() const { return _accepting; }
    [[nodiscard]] std::span<const std::byte> pushData() const { return {_pushData.data(), _pushBytes}; }
    [[nodiscard]] std::span<const CommandLabel> labels() const { return _labels.entries(); }
    [[nodiscard]] std::span<const RenderingInfo> renderingInfos() const { return _renderingInfos.entries(); }
    [[nodiscard]] std::span<const CommandDescriptorBinding> descriptorBindings() const
    {
        return _descriptorBindings.entries();
    }
    [[nodiscard]] std::span<const CommandBufferCopy> bufferCopies() const { return _bufferCopies.entries(); }
    [[nodiscard]] std::span<const CommandImageCopy> imageCopies() const { return _imageCopies.entries(); }
    [[nodiscard]] std::span<const CommandBufferImageCopy> bufferImageCopies() const
    {
        return _bufferImageCopies.entries();
    }
    [[nodiscard]] std::span<const CommandImageBufferCopy> imageBufferCopies() const
    {
        return _imageBufferCopies.entries();
    }
    [[nodiscard]] std::span<const CommandImageTransition> imageTransitions() const
    {
        return _imageTransitions.entries();
    }
    [[nodiscard]] std::span<const CommandFillBuffer> fills() const { return _fills.entries(); }
    [[nodiscard]] std::span<const CommandBufferBarrier> bufferBarriers() const { return _barriers.entries(); }
    [[nodiscard]] std::span<const CommandIndirectCount> indirectCounts() const { return _indirectCounts.entries(); }

    /// Storage this recorder currently owns. Not test-only: a caller sizing the next frame's
    /// reserve plan reads it, and the steady-state gate compares two snapshots.
    [[nodiscard]] FCommandStreamCapacity capacity() const
    {
        std::size_t labelStrings = 0;
        for (const CommandLabel& label : _labels.entries()) {
            labelStrings += label.name.capacity();
        }
        std::size_t copyRegions = 0;
        for (const CommandImageCopy& copy : _imageCopies.entries()) {
            copyRegions += copy.regions.capacity();
        }
        for (const CommandBufferImageCopy& copy : _bufferImageCopies.entries()) {
            copyRegions += copy.regions.capacity();
        }
        for (const CommandImageBufferCopy& copy : _imageBufferCopies.entries()) {
            copyRegions += copy.regions.capacity();
        }
        std::size_t descriptorBinds = 0;
        for (const CommandDescriptorBinding& bind : _descriptorBindings.entries()) {
            descriptorBinds += bind.sets.capacity() + bind.offsets.capacity();
        }
        return FCommandStreamCapacity{
            .commands        = _commands.capacity(),
            .pushDataBytes   = _pushData.capacity(),
            .labels          = _labels.capacity(),
            .labelStrings    = labelStrings,
            .renderingInfos  = _renderingInfos.capacity(),
            .descriptorBinds = descriptorBinds,
            .bufferCopies    = _bufferCopies.capacity(),
            .imageCopies     = _imageCopies.capacity(),
            .copyRegions     = copyRegions,
            .transitions     = _imageTransitions.capacity(),
            .fills           = _fills.capacity(),
            .barriers        = _barriers.capacity(),
            .indirectCounts  = _indirectCounts.capacity(),
        };
    }

    void bindPipeline(IGraphicsPipeline* pipeline)
    {
        Command command{ECommandOp::BindPipeline};
        command.payload.ref.ptr = pipeline;
        push(command);
    }

    void bindComputePipeline(IComputePipeline* pipeline)
    {
        Command command{ECommandOp::BindComputePipeline};
        command.payload.ref.ptr = pipeline;
        push(command);
    }

    void bindVertexBuffer(uint32_t binding, const IBuffer* buffer, uint64_t offset)
    {
        Command command{ECommandOp::BindVertexBuffer};
        command.payload.ref.ptr = buffer;
        command.payload.ref.u64 = offset;
        command.payload.i[4]    = binding;
        push(command);
    }

    void bindIndexBuffer(IBuffer* buffer, uint64_t offset, bool use16BitIndices)
    {
        Command command{ECommandOp::BindIndexBuffer};
        command.payload.ref.ptr = buffer;
        command.payload.ref.u64 = offset;
        command.payload.i[4]    = use16BitIndices ? 1u : 0u;
        push(command);
    }

    void draw(uint32_t vertexCount, uint32_t instanceCount, uint32_t firstVertex, uint32_t firstInstance)
    {
        Command command{ECommandOp::Draw};
        command.payload.i[0] = vertexCount;
        command.payload.i[1] = instanceCount;
        command.payload.i[2] = firstVertex;
        command.payload.i[3] = firstInstance;
        push(command);
    }

    void drawIndexed(uint32_t indexCount, uint32_t instanceCount, uint32_t firstIndex, int32_t vertexOffset,
                     uint32_t firstInstance)
    {
        Command command{ECommandOp::DrawIndexed};
        command.payload.i[0] = indexCount;
        command.payload.i[1] = instanceCount;
        command.payload.i[2] = firstIndex;
        command.payload.i[3] = static_cast<uint32_t>(vertexOffset);
        command.payload.i[4] = firstInstance;
        push(command);
    }

    void setViewport(float x, float y, float width, float height, float minDepth, float maxDepth)
    {
        Command command{ECommandOp::SetViewport};
        command.payload.f[0] = x;
        command.payload.f[1] = y;
        command.payload.f[2] = width;
        command.payload.f[3] = height;
        command.payload.f[4] = minDepth;
        command.payload.f[5] = maxDepth;
        push(command);
    }

    void setScissor(int32_t x, int32_t y, uint32_t width, uint32_t height)
    {
        Command command{ECommandOp::SetScissor};
        command.payload.i[0] = static_cast<uint32_t>(x);
        command.payload.i[1] = static_cast<uint32_t>(y);
        command.payload.i[2] = width;
        command.payload.i[3] = height;
        push(command);
    }

    void setCullMode(uint32_t cullMode)
    {
        Command command{ECommandOp::SetCullMode};
        command.payload.i[0] = cullMode;
        push(command);
    }

    void setPolygonMode(uint32_t polygonMode)
    {
        Command command{ECommandOp::SetPolygonMode};
        command.payload.i[0] = polygonMode;
        push(command);
    }

    void setDepthBias(float constantFactor, float clamp, float slopeFactor)
    {
        Command command{ECommandOp::SetDepthBias};
        command.payload.f[0] = constantFactor;
        command.payload.f[1] = clamp;
        command.payload.f[2] = slopeFactor;
        push(command);
    }

    /// Push-constant bytes go to the byte table so the command array keeps its stride. The offset
    /// is the entry's byte position in the table, not a pointer: replay asks the same table.
    void pushConstants(IPipelineLayout* layout, uint32_t stages, uint32_t targetOffset, const void* data,
                       uint32_t size)
    {
        Command command{ECommandOp::PushConstants};
        command.payload.ref.ptr = layout;
        command.payload.i[2]    = stages;
        command.payload.i[3]    = static_cast<uint32_t>(_pushBytes);
        command.payload.i[4]    = size;
        command.payload.i[5]    = targetOffset;
        if (size > 0) {
            const auto* bytes = static_cast<const std::byte*>(data);
            if (_pushData.size() < _pushBytes + size) {
                _pushData.resize(_pushBytes + size);
            }
            std::memcpy(_pushData.data() + _pushBytes, bytes, size);
            _pushBytes += size;
        }
        push(command);
    }

    void debugBeginLabel(const char* labelName, const float* colorRGBA)
    {
        Command command{ECommandOp::DebugBeginLabel};
        command.payload.i[0] = addLabel(labelName, colorRGBA);
        push(command);
    }

    void debugEndLabel() { push(Command{ECommandOp::DebugEndLabel}); }

    void beginRendering(const RenderingInfo& info)
    {
        Command command{ECommandOp::BeginRendering};
        command.payload.i[0] = addRenderingInfo(info);
        push(command);
    }

    void endRendering(const RenderingInfo& info = {})
    {
        Command command{ECommandOp::EndRendering};
        command.payload.i[0] = addRenderingInfo(info);
        push(command);
    }

    void bindDescriptorSets(IPipelineLayout* layout, uint32_t firstSet,
                            const std::vector<DescriptorSetHandle>& sets,
                            const std::vector<uint32_t>& offsets, ECommandBindPoint bindPoint)
    {
        CommandDescriptorBinding& binding = _descriptorBindings.acquire();
        binding.layout                    = layout;
        binding.firstSet                  = firstSet;
        binding.bindPoint                 = bindPoint;
        binding.sets.assign(sets.begin(), sets.end());
        binding.offsets.assign(offsets.begin(), offsets.end());

        Command command{ECommandOp::BindDescriptorSets};
        command.payload.i[0] = static_cast<uint32_t>(_descriptorBindings.size() - 1);
        push(command);
    }

    void dispatch(uint32_t groupCountX, uint32_t groupCountY, uint32_t groupCountZ)
    {
        Command command{ECommandOp::Dispatch};
        command.payload.i[0] = groupCountX;
        command.payload.i[1] = groupCountY;
        command.payload.i[2] = groupCountZ;
        push(command);
    }

    void dispatchIndirect(IBuffer* buffer, uint64_t offset)
    {
        Command command{ECommandOp::DispatchIndirect};
        command.payload.ref.ptr = buffer;
        command.payload.ref.u64 = offset;
        push(command);
    }

    void drawIndirect(IBuffer* buffer, uint64_t offset, uint32_t drawCount, uint32_t stride)
    {
        Command command{ECommandOp::DrawIndirect};
        command.payload.ref.ptr = buffer;
        command.payload.ref.u64 = offset;
        command.payload.i[4]    = drawCount;
        command.payload.i[5]    = stride;
        push(command);
    }

    void drawIndexedIndirect(IBuffer* buffer, uint64_t offset, uint32_t drawCount, uint32_t stride)
    {
        Command command{ECommandOp::DrawIndexedIndirect};
        command.payload.ref.ptr = buffer;
        command.payload.ref.u64 = offset;
        command.payload.i[4]    = drawCount;
        command.payload.i[5]    = stride;
        push(command);
    }

    void drawIndexedIndirectCount(IBuffer* drawBuffer, uint64_t drawOffset, IBuffer* countBuffer,
                                  uint64_t countOffset, uint32_t maxDrawCount, uint32_t stride)
    {
        CommandIndirectCount& info = _indirectCounts.acquire();
        info.drawBuffer            = drawBuffer;
        info.drawOffset            = drawOffset;
        info.countBuffer           = countBuffer;
        info.countOffset           = countOffset;
        info.maxDrawCount          = maxDrawCount;
        info.stride                = stride;

        Command command{ECommandOp::DrawIndexedIndirectCount};
        command.payload.i[0] = static_cast<uint32_t>(_indirectCounts.size() - 1);
        push(command);
    }

    void copyBuffer(IBuffer* src, IBuffer* dst, uint64_t size, uint64_t srcOffset, uint64_t dstOffset)
    {
        CommandBufferCopy& info = _bufferCopies.acquire();
        info.src                = src;
        info.dst                = dst;
        info.size               = size;
        info.srcOffset          = srcOffset;
        info.dstOffset          = dstOffset;

        Command command{ECommandOp::CopyBuffer};
        command.payload.i[0] = static_cast<uint32_t>(_bufferCopies.size() - 1);
        push(command);
    }

    void copyImage(IImage* src, EImageLayout::T srcLayout, IImage* dst, EImageLayout::T dstLayout,
                   const std::vector<ImageCopy>& regions)
    {
        CommandImageCopy& info = _imageCopies.acquire();
        info.src               = src;
        info.dst               = dst;
        info.srcLayout         = srcLayout;
        info.dstLayout         = dstLayout;
        info.regions.assign(regions.begin(), regions.end());

        Command command{ECommandOp::CopyImage};
        command.payload.i[0] = static_cast<uint32_t>(_imageCopies.size() - 1);
        push(command);
    }

    void copyBufferToImage(IBuffer* buffer, IImage* image, EImageLayout::T layout,
                           const std::vector<BufferImageCopy>& regions)
    {
        CommandBufferImageCopy& info = _bufferImageCopies.acquire();
        info.buffer                  = buffer;
        info.image                   = image;
        info.layout                  = layout;
        info.regions.assign(regions.begin(), regions.end());

        Command command{ECommandOp::CopyBufferToImage};
        command.payload.i[0] = static_cast<uint32_t>(_bufferImageCopies.size() - 1);
        push(command);
    }

    void copyImageToBuffer(IImage* image, EImageLayout::T layout, IBuffer* buffer,
                           const std::vector<BufferImageCopy>& regions)
    {
        CommandImageBufferCopy& info = _imageBufferCopies.acquire();
        info.image                   = image;
        info.buffer                  = buffer;
        info.layout                  = layout;
        info.regions.assign(regions.begin(), regions.end());

        Command command{ECommandOp::CopyImageToBuffer};
        command.payload.i[0] = static_cast<uint32_t>(_imageBufferCopies.size() - 1);
        push(command);
    }

    void transitionImageLayout(IImage* image, EImageLayout::T oldLayout, EImageLayout::T newLayout,
                               const ImageSubresourceRange* subresourceRange, bool bAutoResolve)
    {
        CommandImageTransition& info = _imageTransitions.acquire();
        info.image                   = image;
        info.oldLayout               = oldLayout;
        info.newLayout               = newLayout;
        info.bAutoResolve            = bAutoResolve;
        info.bHasRange               = subresourceRange != nullptr;
        if (subresourceRange != nullptr) {
            info.range = *subresourceRange;
        }

        Command command{ECommandOp::TransitionImageLayout};
        command.payload.i[0] = static_cast<uint32_t>(_imageTransitions.size() - 1);
        push(command);
    }

    void fillBuffer(IBuffer* buffer, uint64_t offset, uint64_t size, uint32_t value)
    {
        CommandFillBuffer& info = _fills.acquire();
        info.buffer             = buffer;
        info.offset             = offset;
        info.size               = size;
        info.value              = value;

        Command command{ECommandOp::FillBuffer};
        command.payload.i[0] = static_cast<uint32_t>(_fills.size() - 1);
        push(command);
    }

    void bufferMemoryBarrier(IBuffer* buffer, EPipelineStage::T srcStage, EPipelineStage::T dstStage,
                             EResourceAccess::T srcAccess, EResourceAccess::T dstAccess, uint64_t offset,
                             uint64_t size)
    {
        CommandBufferBarrier& info = _barriers.acquire();
        info.buffer                = buffer;
        info.srcStage              = srcStage;
        info.dstStage              = dstStage;
        info.srcAccess             = srcAccess;
        info.dstAccess             = dstAccess;
        info.offset                = offset;
        info.size                  = size;

        Command command{ECommandOp::BufferMemoryBarrier};
        command.payload.i[0] = static_cast<uint32_t>(_barriers.size() - 1);
        push(command);
    }

    void beginGpuPass(const char* passName)
    {
        Command command{ECommandOp::BeginGpuPass};
        command.payload.i[0] = addLabel(passName, nullptr);
        push(command);
    }

    void endGpuPass() { push(Command{ECommandOp::EndGpuPass}); }

  private:
    void push(const Command& command)
    {
        if (!_accepting) {
            return;
        }
        if (_commandCount == _commands.size()) {
            _commands.push_back(command);
        }
        else {
            _commands[_commandCount] = command;
        }
        ++_commandCount;
    }

    uint32_t addLabel(const char* labelName, const float* colorRGBA)
    {
        const std::size_t index = _labels.size();
        CommandLabel&     label = _labels.acquire();
        label.name.assign(labelName != nullptr ? labelName : "");
        label.bHasColor = colorRGBA != nullptr;
        if (colorRGBA != nullptr) {
            std::copy_n(colorRGBA, 4, label.color.begin());
        }
        return static_cast<uint32_t>(index);
    }

    uint32_t addRenderingInfo(const RenderingInfo& info)
    {
        const std::size_t index = _renderingInfos.size();
        _renderingInfos.acquire() = info;
        return static_cast<uint32_t>(index);
    }

  private:
    std::vector<Command>         _commands;
    std::size_t                  _commandCount = 0;
    bool                         _accepting    = true;
    std::vector<std::byte>       _pushData;
    std::size_t                  _pushBytes = 0;
    CommandTable<CommandLabel>   _labels;
    CommandTable<RenderingInfo>  _renderingInfos;
    CommandTable<CommandDescriptorBinding> _descriptorBindings;
    CommandTable<CommandBufferCopy>        _bufferCopies;
    CommandTable<CommandImageCopy>         _imageCopies;
    CommandTable<CommandBufferImageCopy>   _bufferImageCopies;
    CommandTable<CommandImageBufferCopy>   _imageBufferCopies;
    CommandTable<CommandImageTransition>   _imageTransitions;
    CommandTable<CommandFillBuffer>        _fills;
    CommandTable<CommandBufferBarrier>     _barriers;
    CommandTable<CommandIndirectCount>     _indirectCounts;
};

/// Injects the stream once, in record order. A sink implements every apply* below; applyUnsupported
/// is the escape for an op that a sink has not caught up with, so an unsupported command is
/// reported rather than dropped silently.
template <class Sink>
void replayCommands(Sink& sink, const CommandStream& stream)
{
    for (const Command& command : stream.commands()) {
        switch (command.op) {
            case ECommandOp::BindPipeline:
                sink.applyBindPipeline(static_cast<IGraphicsPipeline*>(const_cast<void*>(command.payload.ref.ptr)));
                break;
            case ECommandOp::BindComputePipeline:
                sink.applyBindComputePipeline(
                    static_cast<IComputePipeline*>(const_cast<void*>(command.payload.ref.ptr)));
                break;
            case ECommandOp::BindVertexBuffer:
                sink.applyBindVertexBuffer(command.payload.i[4],
                                           static_cast<const IBuffer*>(command.payload.ref.ptr),
                                           command.payload.ref.u64);
                break;
            case ECommandOp::BindIndexBuffer:
                sink.applyBindIndexBuffer(static_cast<IBuffer*>(const_cast<void*>(command.payload.ref.ptr)),
                                          command.payload.ref.u64, command.payload.i[4] != 0);
                break;
            case ECommandOp::Draw:
                sink.applyDraw(command.payload.i[0], command.payload.i[1], command.payload.i[2],
                               command.payload.i[3]);
                break;
            case ECommandOp::DrawIndexed:
                sink.applyDrawIndexed(command.payload.i[0], command.payload.i[1], command.payload.i[2],
                                      static_cast<int32_t>(command.payload.i[3]), command.payload.i[4]);
                break;
            case ECommandOp::SetViewport:
                sink.applySetViewport(command.payload.f[0], command.payload.f[1], command.payload.f[2],
                                      command.payload.f[3], command.payload.f[4], command.payload.f[5]);
                break;
            case ECommandOp::SetScissor:
                sink.applySetScissor(static_cast<int32_t>(command.payload.i[0]),
                                     static_cast<int32_t>(command.payload.i[1]), command.payload.i[2],
                                     command.payload.i[3]);
                break;
            case ECommandOp::SetCullMode:
                sink.applySetCullMode(static_cast<ECullMode::T>(command.payload.i[0]));
                break;
            case ECommandOp::SetPolygonMode:
                sink.applySetPolygonMode(static_cast<EPolygonMode::T>(command.payload.i[0]));
                break;
            case ECommandOp::SetDepthBias:
                sink.applySetDepthBias(command.payload.f[0], command.payload.f[1], command.payload.f[2]);
                break;
            case ECommandOp::PushConstants: {
                const std::span<const std::byte> data = stream.pushData();
                sink.applyPushConstants(static_cast<IPipelineLayout*>(const_cast<void*>(command.payload.ref.ptr)),
                                        static_cast<EShaderStage::T>(command.payload.i[2]), command.payload.i[5],
                                        command.payload.i[4], data.data() + command.payload.i[3]);
                break;
            }
            case ECommandOp::DebugBeginLabel: {
                const CommandLabel& label = stream.labels()[command.payload.i[0]];
                sink.applyDebugBeginLabel(label.name.c_str(), label.bHasColor ? label.color.data() : nullptr);
                break;
            }
            case ECommandOp::DebugEndLabel:
                sink.applyDebugEndLabel();
                break;
            case ECommandOp::BeginRendering:
                sink.applyBeginRendering(stream.renderingInfos()[command.payload.i[0]]);
                break;
            case ECommandOp::EndRendering:
                sink.applyEndRendering(stream.renderingInfos()[command.payload.i[0]]);
                break;
            case ECommandOp::BindDescriptorSets:
                sink.applyBindDescriptorSets(stream.descriptorBindings()[command.payload.i[0]]);
                break;
            case ECommandOp::Dispatch:
                sink.applyDispatch(command.payload.i[0], command.payload.i[1], command.payload.i[2]);
                break;
            case ECommandOp::DispatchIndirect:
                sink.applyDispatchIndirect(static_cast<IBuffer*>(const_cast<void*>(command.payload.ref.ptr)),
                                           command.payload.ref.u64);
                break;
            case ECommandOp::DrawIndirect:
                sink.applyDrawIndirect(static_cast<IBuffer*>(const_cast<void*>(command.payload.ref.ptr)),
                                       command.payload.ref.u64, command.payload.i[4], command.payload.i[5]);
                break;
            case ECommandOp::DrawIndexedIndirect:
                sink.applyDrawIndexedIndirect(static_cast<IBuffer*>(const_cast<void*>(command.payload.ref.ptr)),
                                              command.payload.ref.u64, command.payload.i[4],
                                              command.payload.i[5]);
                break;
            case ECommandOp::DrawIndexedIndirectCount:
                sink.applyDrawIndexedIndirectCount(stream.indirectCounts()[command.payload.i[0]]);
                break;
            case ECommandOp::CopyBuffer:
                sink.applyCopyBuffer(stream.bufferCopies()[command.payload.i[0]]);
                break;
            case ECommandOp::CopyImage:
                sink.applyCopyImage(stream.imageCopies()[command.payload.i[0]]);
                break;
            case ECommandOp::CopyBufferToImage:
                sink.applyCopyBufferToImage(stream.bufferImageCopies()[command.payload.i[0]]);
                break;
            case ECommandOp::CopyImageToBuffer:
                sink.applyCopyImageToBuffer(stream.imageBufferCopies()[command.payload.i[0]]);
                break;
            case ECommandOp::TransitionImageLayout:
                sink.applyTransitionImageLayout(stream.imageTransitions()[command.payload.i[0]]);
                break;
            case ECommandOp::FillBuffer:
                sink.applyFillBuffer(stream.fills()[command.payload.i[0]]);
                break;
            case ECommandOp::BufferMemoryBarrier:
                sink.applyBufferMemoryBarrier(stream.bufferBarriers()[command.payload.i[0]]);
                break;
            case ECommandOp::BeginGpuPass:
                sink.applyBeginGpuPass(stream.labels()[command.payload.i[0]].name.c_str());
                break;
            case ECommandOp::EndGpuPass:
                sink.applyEndGpuPass();
                break;
            default:
                sink.applyUnsupported(command);
                break;
        }
    }
}

} // namespace ya
