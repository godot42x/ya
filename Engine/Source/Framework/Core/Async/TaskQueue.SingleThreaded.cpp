#include "Core/Async/TaskQueue.h"

#include "Core/Async/Multithreading.h"
#include "Core/Log.h"
#include "Core/Profiling/Instrumentor.h"

#include <deque>

namespace ya
{

static_assert(!threading::kMultithreadingEnabled,
              "TaskQueue.SingleThreaded.cpp is the executor: it must not be compiled into a multi-threaded build");

namespace
{

/// The single-threaded model's state: one FIFO and nothing that can wait on it. No thread, no mutex, no
/// condition variable -- the only "worker" is the thread that calls processMainThreadCallbacks, which in
/// a product is the frame loop and in a test is whatever pumps it.
std::deque<std::function<void()>>& pendingTasks()
{
    static std::deque<std::function<void()>> tasks;
    return tasks;
}

} // namespace

void TaskQueue::ensureExecutorStorage()
{
}

void TaskQueue::start(uint32_t numThreads)
{
    // Nothing to start: the executor is the calling thread. The argument is kept because callers still
    // pass a worker count to the same interface (and a multi-threaded build of the same code uses it).
    (void)numThreads;
    setShuttingDown(false);
    _running.store(true, std::memory_order_release);
    YA_CORE_INFO("TaskQueue: single-threaded executor ready (work runs when the frame drives it, "
                 "requested {} worker(s) ignored)",
                 numThreads);
}

void TaskQueue::stopImpl(bool bLog)
{
    if (bLog) {
        YA_PROFILE_FUNCTION_LOG();
    }
    setShuttingDown(true);
    if (!isRunning()) return;

    pendingTasks().clear();
    while (_mainThreadCallbacks.tryPop()) {
    }
    _running.store(false, std::memory_order_release);

    if (bLog) {
        YA_CORE_INFO("TaskQueue: single-threaded executor stopped");
    }
}

void TaskQueue::enqueue(std::function<void()> task)
{
    pendingTasks().push_back(std::move(task));
}

void TaskQueue::processMainThreadCallbacks(uint32_t maxCallbacks)
{
    // Run what is queued as of this drive, then deliver its callbacks. The depth is captured first so work
    // that enqueues more work cannot extend this drive forever -- that work runs on the next one, which is
    // the frame after, exactly like a pool that had not gotten to it yet.
    const size_t queued = pendingTasks().size();
    for (size_t ran = 0; ran < queued && !pendingTasks().empty(); ++ran) {
        std::function<void()> task = std::move(pendingTasks().front());
        pendingTasks().pop_front();
        task();
    }

    deliverCallbacks(maxCallbacks);
}

size_t TaskQueue::pendingCount() const
{
    return pendingTasks().size();
}

} // namespace ya
