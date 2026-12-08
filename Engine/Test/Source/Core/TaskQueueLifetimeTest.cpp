#include "Core/Async/TaskQueue.h"

#include <gtest/gtest.h>

#include <atomic>

namespace ya
{
namespace
{

/// Constructed at load time, so destroyed after `TaskQueue::get()`'s instance (created during the
/// run): submitting from here is what used to lock a destroyed mutex and terminate the process
/// once every test had already passed. Now the queue marks itself shut down when it stops, so this
/// submission is dropped instead of run.
struct SubmitsAtProcessExit
{
    ~SubmitsAtProcessExit()
    {
        (void)TaskQueue::get().submit([] { return 0; });
    }
};

SubmitsAtProcessExit g_submitsAtProcessExit;

} // namespace

} // namespace ya

namespace ya
{

TEST(TaskQueueLifetimeTest, AStaticDestructorCanStillSubmitAfterTheTestsPassed)
{
    TaskQueue& queue = TaskQueue::get();
    queue.start(1);

    std::atomic<int> ran{0};
    queue.submit([&ran] {
                     ran.fetch_add(1, std::memory_order_release);
                     return 0;
                 })
        .get();
    EXPECT_EQ(ran.load(std::memory_order_acquire), 1);

    queue.stop();
}

TEST(TaskQueueLifetimeTest, ASubmitAfterStopIsDroppedInsteadOfRunning)
{
    TaskQueue& queue = TaskQueue::get();
    queue.start(1);

    std::atomic<int> ran{0};
    queue.submit([&ran] {
                     ran.fetch_add(1, std::memory_order_release);
                     return 0;
                 })
        .get();
    EXPECT_EQ(ran.load(std::memory_order_acquire), 1);

    queue.stop();

    // No worker can run it and no caller should wait on it: the handle is the invalid one a dropped
    // submission returns, and the work never executes.
    const auto dropped = queue.submit([&ran] {
        ran.fetch_add(1, std::memory_order_release);
        return 0;
    });
    EXPECT_FALSE(dropped.valid());
    EXPECT_EQ(dropped.getStatus(), ETaskStatus::Failed);
    EXPECT_EQ(ran.load(std::memory_order_acquire), 1);
}

} // namespace ya
