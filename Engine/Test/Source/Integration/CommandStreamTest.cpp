// The command stream is the backend-agnostic half of a command buffer: fixed-stride POD commands,
// inline recording, ordered replay. Tens of thousands of commands per frame is the target, so the
// microbenchmark below is part of the test, not a comment.

#include "RHI/Core/CommandStream.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <string>
#include <type_traits>
#include <vector>

namespace
{

/// Replays the whole op set into strings. Every op is implemented (applyUnsupported is the escape
/// for an op added to the enum before a sink caught up), so a silent drop would show as a missing
/// or reordered call below.
struct RecordingSink
{
    std::vector<std::string> calls;

    void applyBindPipeline(ya::IGraphicsPipeline*) { calls.emplace_back("pipeline"); }
    void applyBindComputePipeline(ya::IComputePipeline*) { calls.emplace_back("computePipeline"); }
    void applyBindVertexBuffer(uint32_t binding, const ya::IBuffer*, uint64_t)
    {
        calls.emplace_back("vertexBuffer:" + std::to_string(binding));
    }
    void applyBindIndexBuffer(ya::IBuffer*, uint64_t, bool) { calls.emplace_back("indexBuffer"); }
    void applyDraw(uint32_t vertexCount, uint32_t, uint32_t, uint32_t)
    {
        calls.emplace_back("draw:" + std::to_string(vertexCount));
    }
    void applyDrawIndexed(uint32_t, uint32_t, uint32_t, int32_t, uint32_t)
    {
        calls.emplace_back("drawIndexed");
    }
    void applySetViewport(float, float, float, float height, float, float)
    {
        calls.emplace_back("viewport:" + std::to_string(static_cast<int>(height)));
    }
    void applySetScissor(int32_t, int32_t, uint32_t, uint32_t) { calls.emplace_back("scissor"); }
    void applySetCullMode(ya::ECullMode::T) { calls.emplace_back("cull"); }
    void applySetPolygonMode(ya::EPolygonMode::T) { calls.emplace_back("polygon"); }
    void applySetDepthBias(float, float, float) { calls.emplace_back("depthBias"); }
    void applyPushConstants(ya::IPipelineLayout* layout, ya::EShaderStage::T, uint32_t targetOffset, uint32_t size,
                            const void* data)
    {
        const auto* bytes = static_cast<const std::byte*>(data);
        calls.emplace_back("push:" + std::to_string(size) + "@" + std::to_string(targetOffset) + ":" +
                           std::to_string(static_cast<int>(bytes[0])) + (layout != nullptr ? ":layout" : ":nolayout"));
    }
    void applyDebugBeginLabel(const char* name, const float* color)
    {
        calls.emplace_back(std::string("label:") + name + (color != nullptr ? ":color" : ""));
    }
    void applyDebugEndLabel() { calls.emplace_back("labelEnd"); }
    void applyBeginRendering(const ya::RenderingInfo& info)
    {
        calls.emplace_back("beginRendering:" + info.label + ":" +
                           std::to_string(static_cast<int>(info.attachments.renderArea.extent.x)) + "x" +
                           std::to_string(static_cast<int>(info.attachments.renderArea.extent.y)) + ":" +
                           std::to_string(info.attachments.colors.size()));
    }
    void applyEndRendering(const ya::RenderingInfo&) { calls.emplace_back("endRendering"); }
    void applyBindDescriptorSets(const ya::CommandDescriptorBinding& binding)
    {
        calls.emplace_back(std::string("descriptors:") +
                           (binding.bindPoint == ya::ECommandBindPoint::Compute ? "compute:" : "graphics:") +
                           std::to_string(binding.firstSet) + ":" + std::to_string(binding.sets.size()) + ":" +
                           std::to_string(binding.offsets.empty() ? 0u : binding.offsets[0]));
    }
    void applyDispatch(uint32_t x, uint32_t y, uint32_t z)
    {
        calls.emplace_back("dispatch:" + std::to_string(x) + "," + std::to_string(y) + "," + std::to_string(z));
    }
    void applyDispatchIndirect(ya::IBuffer*, uint64_t offset)
    {
        calls.emplace_back("dispatchIndirect:" + std::to_string(offset));
    }
    void applyDrawIndirect(ya::IBuffer*, uint64_t, uint32_t drawCount, uint32_t stride)
    {
        calls.emplace_back("drawIndirect:" + std::to_string(drawCount) + ":" + std::to_string(stride));
    }
    void applyDrawIndexedIndirect(ya::IBuffer*, uint64_t, uint32_t, uint32_t)
    {
        calls.emplace_back("drawIndexedIndirect");
    }
    void applyDrawIndexedIndirectCount(const ya::CommandIndirectCount& info)
    {
        calls.emplace_back("drawIndexedIndirectCount:" + std::to_string(info.maxDrawCount));
    }
    void applyCopyBuffer(const ya::CommandBufferCopy& info)
    {
        calls.emplace_back("copyBuffer:" + std::to_string(info.size) + ":" + std::to_string(info.dstOffset));
    }
    void applyCopyImage(const ya::CommandImageCopy& info)
    {
        calls.emplace_back("copyImage:" + std::to_string(info.regions.size()));
    }
    void applyCopyBufferToImage(const ya::CommandBufferImageCopy& info)
    {
        calls.emplace_back("copyBufferToImage:" + std::to_string(info.regions.size()));
    }
    void applyCopyImageToBuffer(const ya::CommandImageBufferCopy& info)
    {
        calls.emplace_back("copyImageToBuffer:" + std::to_string(info.regions.size()));
    }
    void applyTransitionImageLayout(const ya::CommandImageTransition& info)
    {
        calls.emplace_back(std::string("transition:") +
                           (info.bAutoResolve ? "auto" : std::to_string(int(info.oldLayout))) + "->" +
                           std::to_string(int(info.newLayout)) + (info.bHasRange ? ":range" : ":whole"));
    }
    void applyFillBuffer(const ya::CommandFillBuffer& info)
    {
        calls.emplace_back("fillBuffer:" + std::to_string(info.value));
    }
    void applyBufferMemoryBarrier(const ya::CommandBufferBarrier&) { calls.emplace_back("barrier"); }
    void applyBeginGpuPass(const char* passName) { calls.emplace_back(std::string("gpuPass:") + passName); }
    void applyEndGpuPass() { calls.emplace_back("gpuPassEnd"); }
    void applyUnsupported(const ya::Command&) { calls.emplace_back("unsupported"); }
};

/// One frame's worth of the command mix a renderer actually records: hot inline ops, one rendering
/// scope, a descriptor bind, a push constant, a label and a transition. The steady-state case below
/// records it twice; its purpose is to keep every side table on the same shape between the runs.
void recordRepresentativeFrame(ya::CommandStream& stream)
{
    ya::RenderingInfo info;
    info.label                  = "gbuffer";
    info.attachments.renderArea = ya::Rect2D{.offset = {0.0f, 0.0f}, .extent = {64.0f, 32.0f}};
    info.attachments.colors.emplace_back();

    stream.debugBeginLabel("frame", nullptr);
    stream.beginGpuPass("gbuffer");
    stream.beginRendering(info);
    stream.bindPipeline(nullptr);
    stream.bindVertexBuffer(0, nullptr, 0);
    stream.bindIndexBuffer(nullptr, 0, false);
    stream.setViewport(0.0f, 0.0f, 64.0f, 32.0f, 0.0f, 1.0f);
    stream.setScissor(0, 0, 64, 32);
    stream.setCullMode(1);
    stream.setPolygonMode(0);
    stream.setDepthBias(1.0f, 0.0f, 2.0f);
    stream.bindDescriptorSets(nullptr, 0, {ya::DescriptorSetHandle{}}, {0u}, ya::ECommandBindPoint::Graphics);
    const float constants[4]{1.0f, 2.0f, 3.0f, 4.0f};
    stream.pushConstants(nullptr, 5, 0, constants, sizeof(constants));
    stream.draw(3, 1, 0, 0);
    stream.drawIndexed(3, 1, 0, 0, 0);
    stream.endRendering();
    stream.endGpuPass();
    const ya::ImageSubresourceRange range{.aspectMask = 1, .baseMipLevel = 0, .levelCount = 1};
    stream.transitionImageLayout(nullptr, ya::EImageLayout::TransferDst, ya::EImageLayout::ShaderReadOnlyOptimal,
                                 &range, false);
    stream.debugEndLabel();
}

} // namespace

TEST(CommandStreamTest, CommandIsAFixedStridePod)
{
    // The static_assert in the header is the contract; this keeps the number visible in a report.
    EXPECT_EQ(sizeof(ya::Command), 32u);
    EXPECT_TRUE(std::is_trivially_copyable_v<ya::Command>);
}

TEST(CommandStreamTest, ReplaysInRecordOrder)
{
    ya::CommandStream stream;
    stream.bindPipeline(nullptr);
    stream.setViewport(0.0f, 0.0f, 8.0f, 4.0f, 0.0f, 1.0f);
    stream.draw(3, 1, 0, 0);
    stream.debugBeginLabel("pass", nullptr);
    stream.pushConstants(nullptr, 1, 16, "A", 1);
    stream.debugEndLabel();

    RecordingSink sink;
    ya::replayCommands(sink, stream);

    const std::vector<std::string> expected{"pipeline", "viewport:4", "draw:3", "label:pass",
                                            "push:1@16:65:nolayout", "labelEnd"};
    EXPECT_EQ(sink.calls, expected);
}

// A rendering scope, a descriptor bind, a copy and a transition do not fit a 24-byte payload, so
// they travel in side tables. The command itself keeps its 32-byte stride: only the index moves.
TEST(CommandStreamTest, ColdCommandsCarryTheirPayloadInSideTables)
{
    ya::CommandStream stream;

    ya::RenderingInfo info;
    info.label                  = "gbuffer";
    info.attachments.renderArea = ya::Rect2D{.offset = {0.0f, 0.0f}, .extent = {64.0f, 32.0f}};
    info.attachments.colors.emplace_back();
    stream.beginRendering(info);

    stream.bindDescriptorSets(nullptr, 2, {ya::DescriptorSetHandle{}}, {40u}, ya::ECommandBindPoint::Graphics);
    stream.bindDescriptorSets(nullptr, 0, {ya::DescriptorSetHandle{}, ya::DescriptorSetHandle{}}, {},
                             ya::ECommandBindPoint::Compute);

    stream.copyBuffer(nullptr, nullptr, 4096, 0, 128);
    stream.copyBufferToImage(nullptr, nullptr, ya::EImageLayout::TransferDst,
                             {ya::BufferImageCopy{}, ya::BufferImageCopy{}});
    const ya::ImageSubresourceRange range{.aspectMask = 1, .baseMipLevel = 0, .levelCount = 1};
    stream.transitionImageLayout(nullptr, ya::EImageLayout::TransferDst,
                                 ya::EImageLayout::ShaderReadOnlyOptimal, &range, false);
    stream.endRendering();

    RecordingSink sink;
    ya::replayCommands(sink, stream);

    const std::vector<std::string> expected{
        "beginRendering:gbuffer:64x32:1",
        "descriptors:graphics:2:1:40",
        "descriptors:compute:0:2:0",
        "copyBuffer:4096:128",
        "copyBufferToImage:2",
        "transition:" + std::to_string(int(ya::EImageLayout::TransferDst)) + "->" +
            std::to_string(int(ya::EImageLayout::ShaderReadOnlyOptimal)) + ":range",
        "endRendering",
    };
    EXPECT_EQ(sink.calls, expected);
    EXPECT_EQ(stream.size(), 7u);
}

TEST(CommandStreamTest, ColdPayloadsAreReleasedWithTheStream)
{
    ya::CommandStream stream;
    ya::RenderingInfo info;
    info.label = "pass";
    stream.beginRendering(info);
    stream.bindDescriptorSets(nullptr, 0, {ya::DescriptorSetHandle{}}, {}, ya::ECommandBindPoint::Graphics);
    stream.copyBuffer(nullptr, nullptr, 1, 0, 0);

    stream.clear();
    EXPECT_TRUE(stream.renderingInfos().empty());
    EXPECT_TRUE(stream.descriptorBindings().empty());
    EXPECT_TRUE(stream.bufferCopies().empty());
}

// The payload union is 24 bytes: an op that carries a pointer (and/or a u64) still needs scalar
// fields, and they live past the pointer. Writing a scalar over the pointer's first word is exactly
// the bug this pins: the recorded pointer reached the sink as a small integer.
TEST(CommandStreamTest, PointerAndScalarsShareThePayloadWithoutOverwritingEachOther)
{
    ya::CommandStream stream;
    auto* layout = reinterpret_cast<ya::IPipelineLayout*>(0x1234'5678);
    auto* buffer = reinterpret_cast<ya::IBuffer*>(0x9abc'def0);

    stream.bindVertexBuffer(1, buffer, 64);
    stream.pushConstants(layout, 5, 16, "A", 1);

    RecordingSink sink;
    ya::replayCommands(sink, stream);

    const std::vector<std::string> expected{"vertexBuffer:1", "push:1@16:65:layout"};
    EXPECT_EQ(sink.calls, expected);
}

TEST(CommandStreamTest, ClearEmptiesTheStreamAndReplayCallsNothing)
{
    ya::CommandStream stream;
    stream.draw(1, 1, 0, 0);
    ASSERT_EQ(stream.size(), 1u);

    stream.clear();
    EXPECT_TRUE(stream.empty());
    EXPECT_TRUE(stream.pushData().empty());

    RecordingSink sink;
    ya::replayCommands(sink, stream);
    EXPECT_TRUE(sink.calls.empty());
}

TEST(CommandStreamTest, PushConstantBytesLiveInTheByteTable)
{
    ya::CommandStream stream;
    stream.pushConstants(nullptr, 1, 0, "XY", 2);
    stream.draw(3, 1, 0, 0);
    stream.pushConstants(nullptr, 1, 0, "Z", 1);

    ASSERT_EQ(stream.size(), 3u);
    ASSERT_EQ(stream.pushData().size(), 3u);
    EXPECT_EQ(stream.pushData()[0], std::byte{'X'});
    EXPECT_EQ(stream.pushData()[2], std::byte{'Z'});
}

// A steady-state frame is the one the recorder is sized for: every capacity the warm frame grew is
// reused, so recording the same mix again grows nothing. Capacities are the owned storage, so
// "unchanged capacity + unchanged sizes" is "no container had to allocate"; the equality of
// FCommandStreamCapacity is exactly that comparison.
TEST(CommandStreamTest, SteadyStateFrameKeepsEveryCapacity)
{
    ya::CommandStream stream;
    recordRepresentativeFrame(stream);
    const ya::FCommandStreamCapacity warm = stream.capacity();
    const std::size_t                warmCommands = stream.size();
    ASSERT_GT(warmCommands, 0u);

    stream.clear();
    ASSERT_EQ(stream.size(), 0u);
    recordRepresentativeFrame(stream);

    EXPECT_EQ(stream.size(), warmCommands);
    EXPECT_EQ(stream.capacity(), warm) << "a steady-state frame re-grew recorder storage: cold payloads are\n"
                                          "supposed to be reused in place, not destroyed by clear()";
}

// What this catches is a REGRESSION IN THE RECORDING PATH -- a per-command virtual call, an
// allocation, a payload that stops fitting in the fixed stride. Best of three passes: the fast
// pass is the recording cost, while a single pass can be measured under another lane's build and
// report the machine's load as a recorder regression.
TEST(CommandStreamTest, RecordingOneHundredThousandDrawsStaysUnderFiveNanoseconds)
{
    constexpr std::size_t kCommands = 100'000;
    constexpr int         kPasses   = 3;

    ya::CommandStream stream;
    stream.reserve(kCommands);
    const auto record = [&]() {
        stream.clear();
        const auto start = std::chrono::steady_clock::now();
        for (std::size_t i = 0; i < kCommands; ++i) {
            stream.draw(3, 1, 0, 0);
        }
        const auto elapsed = std::chrono::steady_clock::now() - start;
        return std::chrono::duration<double, std::nano>(elapsed).count() / static_cast<double>(kCommands);
    };

    // The first fill faults in the reserved 3.2 MB. That is allocator setup, not the per-command
    // cost this test budgets, and on Windows it is large enough to hide the recording path.
    (void)record();

    double bestNsPerCommand = 1e9;
    for (int pass = 0; pass < kPasses; ++pass) {
        const double nsPerCommand = record();
        bestNsPerCommand = std::min(bestNsPerCommand, nsPerCommand);
        // Reading the size is what stops the loop from being proved dead; it is also the check that
        // every recorded command actually landed.
        ASSERT_EQ(stream.size(), kCommands);
        std::cout << "[ record ] pass " << pass << ": " << nsPerCommand << " ns per command (" << kCommands
                  << " commands, " << sizeof(ya::Command) << " B each)" << std::endl;
    }

    // The budget is the design's claim, not a benchmark: a variant box or a virtual per command costs
    // tens of nanoseconds, so 5 ns separates "inline push" from "abstraction is back".
#if defined(YA_BUILD_DEBUG)
    // Debug codegen has no inlining, so the release budget cannot hold there; a positive timing still
    // proves the loop ran. The budget itself is asserted in the optimized builds.
    EXPECT_GT(bestNsPerCommand, 0.0);
#else
    EXPECT_LT(bestNsPerCommand, 5.0);
#endif
}
