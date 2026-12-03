#include <gtest/gtest.h>

#include "RHI/Core/CommandBuffer.h"
#include "TestNullCommandSink.h"

#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace ya
{
namespace
{

/// Records what replay asked the backend to do, in order. Boundary events (begin/end/execute/flush)
/// are kept separately so a test can compare the injected command sequence across flush policies.
class ObservationSink final : public ICommandSink
{
  public:
    std::vector<std::string> commands;
    std::vector<std::string> boundaries;
    uint32_t                 executes = 0;

    void execute(const CommandStream& stream) override
    {
        ++executes;
        replayCommands(*this, stream);
        boundaries.emplace_back("execute");
    }
    void flush() override { boundaries.emplace_back("flush"); }
    CommandBufferHandle getHandle() const override { return {}; }
    bool begin(bool oneTimeSubmit) override
    {
        boundaries.emplace_back(oneTimeSubmit ? "begin(one)" : "begin");
        return true;
    }
    bool end() override
    {
        boundaries.emplace_back("end");
        return true;
    }
    void reset() override { boundaries.emplace_back("reset"); }
    bool generateMipmaps(IImage*, EImageLayout::T, EImageLayout::T, EMipGenerationMode) override
    {
        commands.emplace_back("generateMipmaps");
        return true;
    }

    void applyBindPipeline(IGraphicsPipeline*) { commands.emplace_back("bindPipeline"); }
    void applyBindComputePipeline(IComputePipeline*) { commands.emplace_back("bindComputePipeline"); }
    void applyBindVertexBuffer(uint32_t, const IBuffer*, uint64_t) { commands.emplace_back("bindVertexBuffer"); }
    void applyBindIndexBuffer(IBuffer*, uint64_t, bool) { commands.emplace_back("bindIndexBuffer"); }
    void applyDraw(uint32_t, uint32_t, uint32_t, uint32_t) { commands.emplace_back("draw"); }
    void applyDrawIndexed(uint32_t, uint32_t, uint32_t, int32_t, uint32_t) { commands.emplace_back("drawIndexed"); }
    void applyDrawIndirect(IBuffer*, uint64_t, uint32_t, uint32_t) { commands.emplace_back("drawIndirect"); }
    void applyDrawIndexedIndirect(IBuffer*, uint64_t, uint32_t, uint32_t) { commands.emplace_back("drawIndexedIndirect"); }
    void applyDrawIndexedIndirectCount(const CommandIndirectCount&) { commands.emplace_back("drawIndexedIndirectCount"); }
    void applyFillBuffer(const CommandFillBuffer&) { commands.emplace_back("fillBuffer"); }
    void applyBufferMemoryBarrier(const CommandBufferBarrier&) { commands.emplace_back("bufferBarrier"); }
    void applySetViewport(float, float, float, float, float, float) { commands.emplace_back("viewport"); }
    void applySetScissor(int32_t, int32_t, uint32_t, uint32_t) { commands.emplace_back("scissor"); }
    void applySetCullMode(ECullMode::T) { commands.emplace_back("cull"); }
    void applySetPolygonMode(EPolygonMode::T) { commands.emplace_back("polygon"); }
    void applySetDepthBias(float, float, float) { commands.emplace_back("depthBias"); }
    void applyBindDescriptorSets(const CommandDescriptorBinding&) { commands.emplace_back("descriptors"); }
    void applyPushConstants(IPipelineLayout*, EShaderStage::T, uint32_t, uint32_t, const void*)
    {
        commands.emplace_back("pushConstants");
    }
    void applyCopyBuffer(const CommandBufferCopy&) { commands.emplace_back("copyBuffer"); }
    void applyDispatch(uint32_t, uint32_t, uint32_t) { commands.emplace_back("dispatch"); }
    void applyDispatchIndirect(IBuffer*, uint64_t) { commands.emplace_back("dispatchIndirect"); }
    void applyCopyBufferToImage(const CommandBufferImageCopy&) { commands.emplace_back("copyBufferToImage"); }
    void applyCopyImageToBuffer(const CommandImageBufferCopy&) { commands.emplace_back("copyImageToBuffer"); }
    void applyCopyImage(const CommandImageCopy&) { commands.emplace_back("copyImage"); }
    void applyBeginRendering(const RenderingInfo&) { commands.emplace_back("beginRendering"); }
    void applyEndRendering(const RenderingInfo&) { commands.emplace_back("endRendering"); }
    void applyTransitionImageLayout(const CommandImageTransition&) { commands.emplace_back("transition"); }
    void applyDebugBeginLabel(const char*, const float*) { commands.emplace_back("labelBegin"); }
    void applyDebugEndLabel() { commands.emplace_back("labelEnd"); }
    void applyBeginGpuPass(const char*) { commands.emplace_back("gpuPassBegin"); }
    void applyEndGpuPass() { commands.emplace_back("gpuPassEnd"); }
    void applyUnsupported(const Command&) { commands.emplace_back("unsupported"); }
};

struct FrameResult
{
    std::vector<std::string> commands;
    std::vector<std::string> boundaries;
    uint32_t                 executes = 0;
};

/// A frame with every command family the stream carries, so a policy test covers the whole surface
/// rather than a couple of hot commands.
void recordRepresentativeFrame(CommandBuffer& buffer)
{
    buffer.debugBeginLabel("frame", nullptr);
    buffer.bindPipeline(nullptr);
    buffer.bindComputePipeline(nullptr);
    buffer.bindVertexBuffer(0, nullptr, 0);
    buffer.bindIndexBuffer(nullptr, 0, false);
    buffer.bindDescriptorSets(nullptr, 0, {}, {});
    const uint32_t pushConstantValue = 7;
    buffer.pushConstants(nullptr, EShaderStage::Vertex, 0, sizeof(pushConstantValue), &pushConstantValue);
    buffer.setViewport(0.0f, 0.0f, 64.0f, 64.0f);
    buffer.setScissor(0, 0, 64, 64);
    buffer.setCullMode(ECullMode::Back);
    buffer.setPolygonMode(EPolygonMode::Fill);
    buffer.setDepthBias(0.1f, 0.0f, 0.2f);

    const RenderingInfo info{};
    buffer.beginRendering(info);
    buffer.draw(3);
    buffer.drawIndexed(3);
    buffer.drawIndirect(nullptr, 0, 1, 12);
    buffer.drawIndexedIndirect(nullptr, 0, 1, 12);
    buffer.drawIndexedIndirectCount(nullptr, 0, nullptr, 0, 1, 12);
    buffer.dispatch(1, 1, 1);
    buffer.dispatchIndirect(nullptr, 0);
    buffer.copyBuffer(nullptr, nullptr, 4);
    buffer.fillBuffer(nullptr, 0, 4, 0);
    buffer.bufferMemoryBarrier(nullptr, EPipelineStage::None, EPipelineStage::None, EResourceAccess::None,
                               EResourceAccess::None, 0, 4);
    buffer.endRendering(info);

    buffer.transitionImageLayout(nullptr, EImageLayout::Undefined, EImageLayout::General);
    buffer.transitionImageLayoutAuto(nullptr, EImageLayout::General);
    buffer.beginGpuPass("pass");
    buffer.endGpuPass();
    buffer.debugEndLabel();
}

FrameResult runFrame(ECommandFlushPolicy policy)
{
    ObservationSink sink;
    CommandBuffer   buffer{sink};
    buffer.setFlushPolicy(policy);
    buffer.begin(true);
    recordRepresentativeFrame(buffer);
    buffer.end();
    return FrameResult{
        .commands   = sink.commands,
        .boundaries = sink.boundaries,
        .executes   = sink.executes,
    };
}

TEST(CommandBufferTest, FlushGranularityDoesNotChangeWhatTheSinkSees)
{
    const FrameResult perFrame   = runFrame(ECommandFlushPolicy::PerFrame);
    const FrameResult perPass    = runFrame(ECommandFlushPolicy::PerPass);
    const FrameResult perCommand = runFrame(ECommandFlushPolicy::PerCommand);

    EXPECT_FALSE(perFrame.commands.empty());
    EXPECT_EQ(perFrame.commands, perPass.commands);
    EXPECT_EQ(perFrame.commands, perCommand.commands);

    // Only the number of injections changes: frame = one, pass = at every scope close, command = one
    // per command. If these were equal, the policy would not be doing anything.
    EXPECT_EQ(perFrame.executes, 1u);
    EXPECT_GT(perPass.executes, perFrame.executes);
    EXPECT_GT(perCommand.executes, perPass.executes);
}

TEST(CommandBufferTest, NothingReachesTheSinkBeforeAFlush)
{
    ObservationSink sink;
    CommandBuffer   buffer{sink};
    buffer.setFlushPolicy(ECommandFlushPolicy::PerFrame);
    buffer.begin();

    buffer.draw(3);
    buffer.retireResource(std::make_shared<int>(1));
    EXPECT_TRUE(sink.commands.empty());
    EXPECT_EQ(buffer.pendingCommands(), 1u);
    EXPECT_TRUE(buffer.isRecording());

    EXPECT_TRUE(buffer.end());
    EXPECT_EQ(sink.commands, std::vector<std::string>{"draw"});
    EXPECT_EQ(buffer.pendingCommands(), 0u);
    EXPECT_FALSE(buffer.isRecording());
}

TEST(CommandBufferTest, GenerateMipmapsFlushesTheRecordingFirst)
{
    ObservationSink sink;
    CommandBuffer   buffer{sink};
    buffer.setFlushPolicy(ECommandFlushPolicy::PerFrame);
    buffer.begin();
    buffer.transitionImageLayout(nullptr, EImageLayout::TransferDst, EImageLayout::TransferDst);

    EXPECT_TRUE(sink.commands.empty());
    EXPECT_TRUE(buffer.generateMipmaps(nullptr, EImageLayout::TransferDst, EImageLayout::ShaderReadOnlyOptimal,
                                        EMipGenerationMode::LinearBlit));
    ASSERT_EQ(sink.commands.size(), 2u);
    EXPECT_EQ(sink.commands[0], "transition");
    EXPECT_EQ(sink.commands[1], "generateMipmaps");
}

TEST(CommandBufferTest, RetiredResourcesLiveUntilTheNextBegin)
{
    ObservationSink sink;
    CommandBuffer   buffer{sink};

    auto resource = std::make_shared<int>(1);
    buffer.begin();
    buffer.retireResource(resource);
    EXPECT_EQ(buffer.retiredResources.size(), 1u);

    buffer.end();
    EXPECT_EQ(buffer.retiredResources.size(), 1u);

    buffer.begin();
    EXPECT_TRUE(buffer.retiredResources.empty());
}

TEST(CommandBufferTest, ARecordingWithoutABackendIsFullyReplayable)
{
    auto sink  = std::make_unique<TestNullCommandSink>();
    auto* seen = sink.get();
    CommandBuffer buffer{std::move(sink)};

    EXPECT_TRUE(buffer.begin(true));
    recordRepresentativeFrame(buffer);
    EXPECT_TRUE(buffer.end());

    EXPECT_TRUE(seen->began);
    EXPECT_TRUE(seen->ended);
    EXPECT_EQ(seen->executes, 1u);
    EXPECT_GT(seen->commands, 0u);
}

} // namespace
} // namespace ya
