#pragma once

#include "RHI/Core/CommandBuffer.h"

namespace ya
{

/// A sink that accepts every recorded command and remembers only that it saw one. Tests that need
/// a command buffer without a backend (and without caring what it drew) use this.
struct TestNullCommandSink : public ICommandSink
{
    uint32_t executes = 0;
    uint32_t commands = 0;
    bool     began    = false;
    bool     ended    = false;
    bool     mipMaps  = false;

    void execute(const CommandStream& stream) override
    {
        ++executes;
        commands += static_cast<uint32_t>(stream.size());
        replayCommands(*this, stream);
    }
    void flush() override {}
    CommandBufferHandle getHandle() const override { return {}; }
    bool begin(bool) override
    {
        began = true;
        return true;
    }
    bool end() override
    {
        ended = true;
        return true;
    }
    void reset() override
    {
        began = false;
        ended = false;
    }
    bool generateMipmaps(IImage*, EImageLayout::T, EImageLayout::T, EMipGenerationMode) override
    {
        mipMaps = true;
        return true;
    }
    void applyBindPipeline(IGraphicsPipeline*) {}
    void applyBindComputePipeline(IComputePipeline*) {}
    void applyBindVertexBuffer(uint32_t, const IBuffer*, uint64_t) {}
    void applyBindIndexBuffer(IBuffer*, uint64_t, bool) {}
    void applyDraw(uint32_t, uint32_t, uint32_t, uint32_t) {}
    void applyDrawIndexed(uint32_t, uint32_t, uint32_t, int32_t, uint32_t) {}
    void applyDrawIndirect(IBuffer*, uint64_t, uint32_t, uint32_t) {}
    void applyDrawIndexedIndirect(IBuffer*, uint64_t, uint32_t, uint32_t) {}
    void applyDrawIndexedIndirectCount(const CommandIndirectCount&) {}
    void applyFillBuffer(const CommandFillBuffer&) {}
    void applyBufferMemoryBarrier(const CommandBufferBarrier&) {}
    void applySetViewport(float, float, float, float, float, float) {}
    void applySetScissor(int32_t, int32_t, uint32_t, uint32_t) {}
    void applySetCullMode(ECullMode::T) {}
    void applySetPolygonMode(EPolygonMode::T) {}
    void applySetDepthBias(float, float, float) {}
    void applyBindDescriptorSets(const CommandDescriptorBinding&) {}
    void applyPushConstants(IPipelineLayout*, EShaderStage::T, uint32_t, uint32_t, const void*) {}
    void applyCopyBuffer(const CommandBufferCopy&) {}
    void applyDispatch(uint32_t, uint32_t, uint32_t) {}
    void applyDispatchIndirect(IBuffer*, uint64_t) {}
    void applyCopyBufferToImage(const CommandBufferImageCopy&) {}
    void applyCopyImageToBuffer(const CommandImageBufferCopy&) {}
    void applyCopyImage(const CommandImageCopy&) {}
    void applyBeginRendering(const RenderingInfo&) {}
    void applyEndRendering(const RenderingInfo&) {}
    void applyTransitionImageLayout(const CommandImageTransition&) {}
    void applyDebugBeginLabel(const char*, const float*) {}
    void applyDebugEndLabel() {}
    void applyBeginGpuPass(const char*) {}
    void applyEndGpuPass() {}
    void applyUnsupported(const Command&) {}
};

} // namespace ya
