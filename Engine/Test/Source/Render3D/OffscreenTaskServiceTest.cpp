#include "Render3D/Common/RenderRuntimeHostServices.h"
#include "Render3D/Services/OffscreenTaskService.h"

#include "RHI/Core/CommandBuffer.h"
#include "RHI/Core/OffscreenJob.h"
#include "RHI/Render.h"

#include "TestNullCommandSink.h"

#include <gtest/gtest.h>

#include <memory>
#include <vector>

namespace ya
{

namespace
{

/// The support sink accepts the recording finish; this one refuses it, which is the device
/// answer the offscreen service has to turn into a job outcome instead of losing the job.
struct RefusingEndSink final : TestNullCommandSink
{
    bool     endAccepted = false;
    uint32_t endCalls    = 0;

    bool end() override
    {
        ended = true;
        ++endCalls;
        return endAccepted;
    }
};

/// The slice of IRender the offscreen service uses: one command buffer, a fence it can wait
/// on, and a submission that counts. Everything else answers nothing -- the service must not
/// need more than this to finish a job.
class OffscreenTestRender final : public IRender
{
  public:
    RefusingEndSink                sink;
    std::shared_ptr<CommandBuffer> commandBuffer = std::make_shared<CommandBuffer>(sink);
    uint32_t                       submissions   = 0;
    uint32_t                       fenceWaits    = 0;

    void destroy() override {}
    void setShaderStorage(std::shared_ptr<ShaderStorage>) override {}
    std::shared_ptr<ShaderStorage> getShaderStorage() override { return nullptr; }
    void allocateCommandBuffers(uint32_t, std::vector<std::shared_ptr<CommandBuffer>>& outBuffers) override
    {
        outBuffers.push_back(commandBuffer);
    }
    void waitIdle() override {}
    CommandBuffer* beginIsolateCommands(const std::string& = "") override { return nullptr; }
    void endIsolateCommands(CommandBuffer*) override {}
    IDescriptorSetHelper* getDescriptorHelper() override { return nullptr; }
    void submitToQueue(const std::vector<void*>&, const std::vector<void*>&, const std::vector<void*>&, void* = nullptr) override
    {
        ++submissions;
    }
    void* createFence(const char* = nullptr) override { return &_fence; }
    void waitFence(void*) override { ++fenceWaits; }
    void destroyFence(void*) override {}
    void* createSemaphore(const char* = nullptr) override { return nullptr; }
    void destroySemaphore(void*) override {}

  private:
    int _fence = 0;
};

/// The host scheduler seam, reduced to the one recording attempt a tick performs.
struct StubOffscreenScheduler final : IOffscreenTaskScheduler
{
    std::shared_ptr<OffscreenJobState> job;

    bool hasOffscreenTasks() const override { return job != nullptr; }
    void updateOffscreenTasks(CommandBuffer*, std::vector<std::shared_ptr<OffscreenJobState>>* submittedJobs) override
    {
        job->phase = EOffscreenJobPhase::Recorded;
        submittedJobs->push_back(job);
        job = nullptr;
    }
};

} // namespace

/// A recording that the device refuses at end() must not vanish: the submitted jobs become
/// Failed, the caller is notified once, and nothing is submitted. Before the failure exit
/// existed, the jobs stayed Recorded and the next tick dropped them -- onFinished never ran.
TEST(OffscreenTaskServiceTest, RefusedEndFailsTheSubmittedJobsAndNotifiesOnce)
{
    OffscreenTestRender render;
    render.sink.endAccepted = false;

    OffscreenTaskService service;
    service.init(&render);

    auto job = std::make_shared<OffscreenJobState>();
    job->debugName = "offscreen.end-refused";
    int finished   = 0;
    job->onFinished = [&finished]() { ++finished; };

    StubOffscreenScheduler scheduler;
    scheduler.job = job;

    service.tick(scheduler);

    EXPECT_EQ(render.sink.endCalls, 1u) << "the tick must have reached the refused end()";
    EXPECT_EQ(render.submissions, 0u) << "a refused recording is never submitted";
    EXPECT_FALSE(service.isPending());
    EXPECT_EQ(job->phase, EOffscreenJobPhase::Failed);
    EXPECT_TRUE(job->hasFailed());
    EXPECT_EQ(finished, 1) << "onFinished must run exactly once for the failed job";

    // A second tick has nothing left to do for this job: it was consumed by the failure exit,
    // not left to be finalized a second time.
    service.tick(scheduler);
    EXPECT_EQ(finished, 1);
}

/// The success path is the contract the failure exit must not disturb: submitted, tracked by
/// the fence, finalized and notified on the next tick.
TEST(OffscreenTaskServiceTest, AcceptedEndSubmitsAndFinalizesOnTheNextTick)
{
    OffscreenTestRender render;
    render.sink.endAccepted = true;

    OffscreenTaskService service;
    service.init(&render);

    auto job = std::make_shared<OffscreenJobState>();
    job->debugName  = "offscreen.end-accepted";
    int finished    = 0;
    job->onFinished = [&finished]() { ++finished; };

    StubOffscreenScheduler scheduler;
    scheduler.job = job;

    service.tick(scheduler);

    EXPECT_EQ(render.sink.endCalls, 1u);
    EXPECT_EQ(render.submissions, 1u);
    EXPECT_TRUE(service.isPending());
    EXPECT_EQ(job->phase, EOffscreenJobPhase::Recorded);
    EXPECT_EQ(finished, 0);

    service.tick(scheduler);

    EXPECT_EQ(render.fenceWaits, 1u);
    EXPECT_FALSE(service.isPending());
    EXPECT_EQ(job->phase, EOffscreenJobPhase::GpuCompleted);
    EXPECT_EQ(finished, 1);
}

} // namespace ya
