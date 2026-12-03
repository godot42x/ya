#include "RHI/Core/CommandBuffer.h"

#include <gtest/gtest.h>

#include <string>
#include <string_view>

namespace ya
{

namespace
{

std::size_t countOf(const std::string& haystack, std::string_view needle)
{
    std::size_t count = 0;
    for (std::size_t at = haystack.find(needle); at != std::string::npos; at = haystack.find(needle, at + needle.size())) {
        ++count;
    }
    return count;
}

/// A sink that refuses one stream when asked to. It counts what reached it, which is how a recording
/// that stopped accepting commands is told apart from one that kept injecting into a broken frame.
struct RefusingSink final : ICommandSink
{
    bool     bRefuseNext = false;
    uint32_t executes    = 0;
    uint32_t commands    = 0;
    bool     ended       = false;

    void execute(const CommandStream& stream) override
    {
        // A refusal describes the stream that met it, the way the GL sink clears its own per execute.
        _refusal.clear();
        ++executes;
        commands += static_cast<uint32_t>(stream.size());
        if (bRefuseNext) {
            bRefuseNext = false;
            _refusal    = "drawIndexed";
        }
    }
    [[nodiscard]] std::string_view lastRefusal() const override { return _refusal; }
    void                           flush() override {}
    [[nodiscard]] CommandBufferHandle getHandle() const override { return {}; }
    bool begin(bool) override { return true; }
    bool end() override
    {
        ended = true;
        return true;
    }
    void reset() override { ended = false; }
    bool generateMipmaps(IImage*, EImageLayout::T, EImageLayout::T, EMipGenerationMode) override { return true; }

  private:
    std::string _refusal;
};

/// 687: one refusal ends the recording. Before this, a command the backend could not replay was
/// logged and the rest of the stream kept arriving -- into a frame that was already wrong, with one
/// message per command to explain it.
TEST(CommandBufferRefusalTest, ARefusedCommandStopsAcceptingTheRest)
{
    RefusingSink   sink;
    CommandBuffer  command(sink);
    // Flush per command so the refusal happens while the recording is still open.
    command.setFlushPolicy(ECommandFlushPolicy::PerCommand);

    testing::internal::CaptureStdout();
    ASSERT_TRUE(command.begin());
    sink.bRefuseNext = true;
    command.draw(3, 1, 0, 0);
    EXPECT_TRUE(command.refused()) << "the recording layer has to learn about the refusal";
    EXPECT_EQ(command.refusal(), std::string_view("drawIndexed")) << "and by name";

    const uint32_t executesAfterRefusal = sink.executes;
    const uint32_t commandsAfterRefusal = sink.commands;
    EXPECT_EQ(executesAfterRefusal, 1u);

    // Commands recorded after a refusal never reach the backend: the frame is already wrong, and
    // replaying them would only move the break further from its cause.
    command.setViewport(0.0f, 0.0f, 16.0f, 16.0f, 0.0f, 1.0f);
    command.draw(3, 1, 0, 0);
    command.draw(6, 1, 0, 0);
    EXPECT_EQ(sink.executes, executesAfterRefusal) << "nothing more is injected after a refusal";
    EXPECT_EQ(sink.commands, commandsAfterRefusal);

    EXPECT_FALSE(command.end()) << "a refused recording answers false";
    EXPECT_TRUE(sink.ended) << "the backend still closes what it already started";

    const std::string log = testing::internal::GetCapturedStdout();
    EXPECT_EQ(countOf(log, "refused 'drawIndexed'"), 1u)
        << "the refusal is reported once, by name; three later commands must not add three more "
           "reports. Captured: "
        << log;
}

/// The same path when nothing is refused: every command reaches the backend and the recording
/// answers true. Without this the case above would also pass if the stream were never injected.
TEST(CommandBufferRefusalTest, AnAcceptedRecordingReachesTheBackend)
{
    RefusingSink  sink;
    CommandBuffer command(sink);
    command.setFlushPolicy(ECommandFlushPolicy::PerCommand);

    ASSERT_TRUE(command.begin());
    command.draw(3, 1, 0, 0);
    command.draw(6, 1, 0, 0);
    EXPECT_FALSE(command.refused());
    EXPECT_EQ(sink.executes, 2u);
    EXPECT_EQ(sink.commands, 2u);
    EXPECT_TRUE(command.end());
    EXPECT_TRUE(sink.ended);
}

/// A refusal belongs to one recording: the next begin() starts clean instead of inheriting a broken
/// state the caller cannot see.
TEST(CommandBufferRefusalTest, TheNextRecordingStartsClean)
{
    RefusingSink   sink;
    CommandBuffer  command(sink);
    command.setFlushPolicy(ECommandFlushPolicy::PerCommand);

    ASSERT_TRUE(command.begin());
    sink.bRefuseNext = true;
    command.draw(3, 1, 0, 0);
    ASSERT_TRUE(command.refused());

    ASSERT_TRUE(command.begin());
    EXPECT_FALSE(command.refused());
    EXPECT_TRUE(command.refusal().empty());
    command.draw(3, 1, 0, 0);
    EXPECT_TRUE(command.end());
}

} // namespace

} // namespace ya
