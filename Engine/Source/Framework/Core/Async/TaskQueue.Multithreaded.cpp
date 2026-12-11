#include "Core/Async/TaskQueue.h"

#include "Core/Async/Multithreading.h"
#include "Core/Log.h"
#include "Core/Profiling/Instrumentor.h"

#include <condition_variable>
#include <mutex>
#include <queue>
#include <thread>
#include <vector>

namespace ya
{

static_assert(threading::kMultithreadingEnabled,
              "TaskQueue.Multithreaded.cpp is the pool: it must not be compiled into a single-threaded build");

namespace
{

/// The multi-threaded model's state: the pool and the queue it sleeps on. It is file-static because the
/// class header must stay free of <thread>/<mutex>/<condition_variable> -- see TaskQueue.h.
struct FWorkerPool
{
    std::vector<std::thread>          workers;
    std::queue<std::function<void()>> tasks;
    mutable std::mutex                queueMutex;
    std::condition_variable           condition;
    std::atomic<bool>                 stopping{false};
};

FWorkerPool& pool()
{
    static FWorkerPool instance;
    return instance;
}

void workerLoop()
{
    FWorkerPool& p = pool();

    while (true) {
        std::function<void()> task;

        {
            std::unique_lock lock(p.queueMutex);
            p.condition.wait(lock, [&p]() {
                return p.stopping.load(std::memory_order_acquire) || !p.tasks.empty();
            });

            if (p.stopping.load(std::memory_order_acquire) && p.tasks.empty()) {
                return;
            }

            task = std::move(p.tasks.front());
            p.tasks.pop();
        }

        task();
    }
}

} // namespace

void TaskQueue::ensureExecutorStorage()
{
    (void)pool();
}

void TaskQueue::start(uint32_t numThreads)
{
    if (isRunning()) return;

    FWorkerPool& p = pool();
    setShuttingDown(false);
    p.stopping.store(false, std::memory_order_release);
    _running.store(true, std::memory_order_release);

    for (uint32_t i = 0; i < numThreads; ++i) {
        p.workers.emplace_back([]() { workerLoop(); });
    }

    YA_CORE_INFO("TaskQueue: started with {} worker threads", numThreads);
}

void TaskQueue::stopImpl(bool bLog)
{
    // From here on `submit` drops: a task enqueued while the workers are leaving would never run,
    // and a caller holding its handle would wait forever.
    setShuttingDown(true);
    if (bLog) {
        YA_PROFILE_FUNCTION_LOG();
    }
    if (!isRunning()) return;

    FWorkerPool& p = pool();
    {
        std::lock_guard lock(p.queueMutex);
        p.stopping.store(true, std::memory_order_release);
    }
    p.condition.notify_all();

    for (auto& worker : p.workers) {
        if (worker.joinable()) {
            worker.join();
        }
    }
    p.workers.clear();
    _running.store(false, std::memory_order_release);

    // Drop anything queued after the workers left, and any callback whose frame will never come.
    {
        std::lock_guard lock(p.queueMutex);
        std::queue<std::function<void()>> empty;
        std::swap(p.tasks, empty);
    }
    while (_mainThreadCallbacks.tryPop()) {
    }

    if (bLog) {
        YA_CORE_INFO("TaskQueue: stopped");
    }
}

void TaskQueue::enqueue(std::function<void()> task)
{
    FWorkerPool& p = pool();
    {
        std::lock_guard lock(p.queueMutex);
        p.tasks.emplace(std::move(task));
    }
    p.condition.notify_one();
}

void TaskQueue::processMainThreadCallbacks(uint32_t maxCallbacks)
{
    // The pool ran beside this frame; there is nothing to execute here -- only callbacks to deliver.
    deliverCallbacks(maxCallbacks);
}

size_t TaskQueue::pendingCount() const
{
    FWorkerPool& p = pool();
    std::lock_guard lock(p.queueMutex);
    return p.tasks.size();
}

} // namespace ya
