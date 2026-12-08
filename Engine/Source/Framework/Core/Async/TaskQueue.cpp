#include "Core/Async/TaskQueue.h"

#include "Core/Log.h"
#include "Core/Profiling/Instrumentor.h"

namespace ya
{

namespace
{

// Trivially destructible on purpose: `submit` reads it even when it is called from a static
// destructor that runs after the queue's own static is gone. It outlives the queue without being
// another object anyone has to destroy.
std::atomic<bool> gQueueShuttingDown{false};

} // namespace

TaskQueue& TaskQueue::get()
{
    static TaskQueue instance;
    return instance;
}

bool TaskQueue::isShuttingDown()
{
    return gQueueShuttingDown.load(std::memory_order_acquire);
}

TaskQueue::~TaskQueue()
{
    // Mark first: a static destructor may still run after this one and submit into it.
    gQueueShuttingDown.store(true, std::memory_order_release);
    stopImpl(/*bLog=*/false);
}
void TaskQueue::start(uint32_t numThreads)
{
    if (_running) return;

    gQueueShuttingDown.store(false, std::memory_order_release);
    _stopping.store(false, std::memory_order_release);
    _running = true;

    for (uint32_t i = 0; i < numThreads; ++i) {
        _workers.emplace_back([this]() { workerLoop(); });
    }

    YA_CORE_INFO("TaskQueue: started with {} worker threads", numThreads);
}

void TaskQueue::stop()
{
    stopImpl(/*bLog=*/true);
}

void TaskQueue::stopImpl(bool bLog)
{
    if (bLog) {
        YA_PROFILE_FUNCTION_LOG();
    }
    // From here on `submit` drops: a task enqueued while the workers are leaving would never run,
    // and a caller holding its handle would wait forever.
    gQueueShuttingDown.store(true, std::memory_order_release);
    if (!_running) return;

    {
        std::lock_guard lock(_queueMutex);
        _stopping.store(true, std::memory_order_release);
    }
    _condition.notify_all();

    for (auto& worker : _workers) {
        if (worker.joinable()) {
            worker.join();
        }
    }
    _workers.clear();
    _running = false;

    while (_mainThreadCallbacks.tryPop()) {
    }

    if (bLog) {
        YA_CORE_INFO("TaskQueue: stopped");
    }
}

void TaskQueue::workerLoop()
{
    while (true) {
        std::function<void()> task;

        {
            std::unique_lock lock(_queueMutex);
            _condition.wait(lock, [this]() {
                return _stopping.load(std::memory_order_acquire) || !_tasks.empty();
            });

            if (_stopping.load(std::memory_order_acquire) && _tasks.empty()) {
                return;
            }

            task = std::move(_tasks.front());
            _tasks.pop();
        }

        task();
    }
}

void TaskQueue::processMainThreadCallbacks(uint32_t maxCallbacks)
{
    // Lock-free pop from MPSC queue — no mutex, no contention.
    uint32_t processed = 0;

    while (auto callback = _mainThreadCallbacks.tryPop()) {
        (*callback)();
        ++processed;

        if (maxCallbacks > 0 && processed >= maxCallbacks) {
            break;
        }
    }
}

size_t TaskQueue::pendingCount() const
{
    std::lock_guard lock(_queueMutex);
    return _tasks.size();
}

} // namespace ya
