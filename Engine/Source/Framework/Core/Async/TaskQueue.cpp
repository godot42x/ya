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
    // Storage first: static destruction is reverse construction, so the instance must be the
    // later object. See ensureExecutorStorage in the model implementation.
    ensureExecutorStorage();
    static TaskQueue instance;
    return instance;
}

bool TaskQueue::isShuttingDown()
{
    return gQueueShuttingDown.load(std::memory_order_acquire);
}

void TaskQueue::setShuttingDown(bool value) noexcept
{
    gQueueShuttingDown.store(value, std::memory_order_release);
}

TaskQueue::~TaskQueue()
{
    // Mark first: a static destructor may still run after this one and submit into it.
    setShuttingDown(true);
    stopImpl(/*bLog=*/false);
}

void TaskQueue::stop()
{
    stopImpl(/*bLog=*/true);
}

void TaskQueue::deliverCallbacks(uint32_t maxCallbacks)
{
    // Lock-free pop from MPSC queue -- no mutex, no contention.
    uint32_t processed = 0;

    while (auto callback = _mainThreadCallbacks.tryPop()) {
        (*callback)();
        ++processed;

        if (maxCallbacks > 0 && processed >= maxCallbacks) {
            break;
        }
    }
}

} // namespace ya
