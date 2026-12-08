#include "RHI/Core/CommandBuffer.h"
#include "RHI/Core/PresentFrame.h"
#include "RHI/Core/RenderSurfaceContext.h"
#include "RHI/Render.h"

#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <vector>

namespace ya
{

namespace
{

/// The surface facts a submission reads: it names one acquired image and counts the presents it is
/// asked for. Everything else on the interface is about the window, not about this contract.
struct CountingSurface final : IRenderSurfaceContext
{
    [[nodiscard]] INativePresentationSurface* getSurface() const override { return nullptr; }
    [[nodiscard]] ISwapchain*    getSwapchain() const override { return nullptr; }
    bool buildPresentationImages(IRenderResourceFactory&, const char*,
                                 std::vector<std::shared_ptr<ImageResource>>&) override
    {
        return false;
    }
    [[nodiscard]] bool isPresentable() const override { return true; }
    void               requestRecreate() override {}
    bool               begin(int32_t* imageIndex) override
    {
        *imageIndex = 0;
        return true;
    }
    [[nodiscard]] CommandBuffer* presentFallbackCommand(uint32_t) override { return nullptr; }
    FPresentResult               present(int32_t) override
    {
        ++presents;
        return FPresentResult::PresentedResult();
    }
    void            waitInFlight() override {}
    [[nodiscard]] void* getCurrentImageAvailableSemaphore() override { return nullptr; }
    [[nodiscard]] void* getRenderFinishedSemaphore() override { return nullptr; }

    uint32_t presents = 0;
};

/// The one device call a frame submission makes. A queued backend can refuse it; GL's answer is in
/// GLRenderPassFrameBufferTest.AnswersWhetherTheSubmittedFrameLanded, because only a real GL context
/// can say what that backend does.
struct StubRender final : IRender
{
    bool     submitAnswer = true;
    uint32_t submits      = 0;

    bool submitFrame(const std::vector<void*>&, const std::vector<void*>&,
                     const std::vector<void*>&) override
    {
        ++submits;
        return submitAnswer;
    }

    void                           destroy() override {}
    void                           setShaderStorage(std::shared_ptr<ShaderStorage>) override {}
    std::shared_ptr<ShaderStorage> getShaderStorage() override { return {}; }
    void allocateCommandBuffers(uint32_t, std::vector<std::shared_ptr<CommandBuffer>>&) override {}
    void waitIdle() override {}
    CommandBuffer*        beginIsolateCommands(const std::string&) override { return nullptr; }
    void                  endIsolateCommands(CommandBuffer*) override {}
    IDescriptorSetHelper* getDescriptorHelper() override { return nullptr; }
    void  submitToQueue(const std::vector<void*>&, const std::vector<void*>&, const std::vector<void*>&,
                        void*) override {}
    void* createSemaphore(const char*) override { return nullptr; }
    void  destroySemaphore(void*) override {}
};

/// 675, the half a device cannot show: a submission the backend refused is not presented, and the
/// caller is told so.
TEST(FrameSubmissionTest, ARefusedSubmissionIsNotPresented)
{
    CountingSurface surface;
    StubRender      render;
    render.submitAnswer = false;

    FPresentFrame frame{.surface = &surface};
    ASSERT_TRUE(acquirePresentFrame(frame));
    ASSERT_TRUE(frame.acquired());

    FFrameSubmission submission;
    ASSERT_TRUE(submission.add(frame, {nullptr}));
    EXPECT_FALSE(submission.submitAndPresent(render)) << "the refusal has to reach the caller";
    EXPECT_EQ(render.submits, 1u);
    EXPECT_EQ(surface.presents, 0u) << "a frame the device refused must not be presented";
}

/// The same path when the backend accepts: one submission, one present. Without this the case above
/// would also pass if presenting never happened at all.
TEST(FrameSubmissionTest, AnAcceptedSubmissionIsPresentedOnce)
{
    CountingSurface surface;
    StubRender      render;

    FPresentFrame frame{.surface = &surface};
    ASSERT_TRUE(acquirePresentFrame(frame));
    ASSERT_TRUE(frame.acquired());

    FFrameSubmission submission;
    ASSERT_TRUE(submission.add(frame, {nullptr}));
    EXPECT_TRUE(submission.submitAndPresent(render));
    EXPECT_EQ(render.submits, 1u);
    EXPECT_EQ(surface.presents, 1u);
}

/// A frame that acquires nothing submits nothing: the fence stays where it was rather than being
/// armed for work that does not exist.
TEST(FrameSubmissionTest, AFrameWithNoAcquiredImageDoesNotSubmit)
{
    CountingSurface surface;
    StubRender      render;

    FPresentFrame frame{.surface = &surface};
    frame.imageIndex = -1;

    FFrameSubmission submission;
    ASSERT_TRUE(submission.add(frame, {}));
    EXPECT_TRUE(submission.submitAndPresent(render));
    EXPECT_EQ(render.submits, 0u);
    EXPECT_EQ(surface.presents, 0u);
}

} // namespace

} // namespace ya
