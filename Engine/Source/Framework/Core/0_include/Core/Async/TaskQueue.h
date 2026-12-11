#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <future>
#include <memory>
#include <type_traits>
#include <utility>

#include "Core/Api.h"
#include "Core/Async/LockFreeQueue.h"

#include "Core/Async/Multithreading.h"

// No <thread>, <mutex> or <condition_variable> here on purpose: this header is the same interface in both
// threading models (Multithreading.h above is the policy), and the single-threaded build must not even
// include the machinery it does not use. The pool lives in Async/TaskQueue.Multithreaded.cpp.

namespace ya
{

/**
 * @brief Status of an async task.
 */
enum class ETaskStatus : uint8_t
{
    Pending,
    Running,
    Completed,
    Failed,
    Cancelled,
};

/**
 * @brief A handle to a submitted async task.
 *
 * Wraps std::shared_future<T> with status tracking.
 * Copy-safe: multiple holders can observe the same task.
 */
template <typename T>
class TaskHandle
{
  public:
    TaskHandle() = default;

    explicit TaskHandle(std::shared_future<T> future, std::shared_ptr<std::atomic<ETaskStatus>> status)
        : _future(std::move(future)), _status(std::move(status))
    {
    }

    /// Current status of the task.
    [[nodiscard]] ETaskStatus getStatus() const
    {
        return _status ? _status->load(std::memory_order_acquire) : ETaskStatus::Failed;
    }

    /// True when the result is ready (Completed or Failed).
    [[nodiscard]] bool isReady() const
    {
        if (!_future.valid()) return false;
        return _future.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
    }

    /// Blocking wait – returns the result or throws on failure. Defined below the queue, because in a
    /// single-threaded build waiting means running the queued work rather than parking the only thread.
    T get();

    /// Non-blocking: if ready, writes result and returns true.
    bool tryGet(T& out)
    {
        if (!isReady()) return false;
        out = _future.get();
        return true;
    }

    [[nodiscard]] bool valid() const { return _future.valid(); }

  private:
    std::shared_future<T>                     _future;
    std::shared_ptr<std::atomic<ETaskStatus>> _status;
};

/**
 * @brief Async work for IO and decode, with one interface and two threading models.
 *
 * The interface is the same in both builds -- submit / submitWithCallback / pendingCount / stop -- so no
 * caller knows which model it is compiled against. What differs is the organisation behind it
 * (Core/Async/Multithreading.h picks it at build time):
 *
 *   multi-threaded  a worker pool runs beside the frame loop. Work runs on a worker; the completion
 *                   callback is queued and delivered by the frame loop on the main thread.
 *
 *   single-threaded no worker, no condition variable: submit() puts the work in one FIFO and the *frame
 *                   loop* runs it (the Tick/MainThreadCallbacks step calls processMainThreadCallbacks).
 *                   A blocking wait means "run what is queued, then return", so it can never park the
 *                   only thread.
 *
 * In both models the completion callback runs on the thread that drains the frame, so every existing
 * caller keeps its thread affinity.
 */
class YA_CORE_API TaskQueue
{
  public:
    static TaskQueue& get();

    /**
     * @brief Start the executor. Safe to call multiple times (no-op if running).
     * @param numThreads Worker count; ignored by a single-threaded build, where the frame thread is the
     *                   only worker and the frame loop decides when work runs.
     */
    void start(uint32_t numThreads = 2);

    /**
     * @brief Stop the executor. Multi-threaded: signal the workers and join them. Single-threaded: drop
     *        whatever is still queued.
     */
    void stop();

    /**
     * @brief Submit a callable to be run by this build's executor.
     * @return TaskHandle<R> where R = return type of func.
     */
    template <typename Func>
    auto submit(Func&& func) -> TaskHandle<std::invoke_result_t<Func>>
    {
        using R = std::invoke_result_t<Func>;

        // Dropped, not queued: after stop() (or from a static destructor that runs after the queue)
        // there is no one to run it, and touching the queue there is what used to turn a green run
        // into SIGABRT. The flag is trivially destructible so reading it is safe here.
        if (isShuttingDown()) {
            return TaskHandle<R>{};
        }

        auto status  = std::make_shared<std::atomic<ETaskStatus>>(ETaskStatus::Pending);
        auto promise = std::make_shared<std::promise<R>>();
        auto future  = promise->get_future().share();

        auto task = [func = std::forward<Func>(func), promise, status]() mutable {
            status->store(ETaskStatus::Running, std::memory_order_release);
            try {
                if constexpr (std::is_void_v<R>) {
                    func();
                    promise->set_value();
                }
                else {
                    promise->set_value(func());
                }
                status->store(ETaskStatus::Completed, std::memory_order_release);
            }
            catch (...) {
                promise->set_exception(std::current_exception());
                status->store(ETaskStatus::Failed, std::memory_order_release);
            }
        };

        enqueue(std::move(task));

        return TaskHandle<R>(std::move(future), std::move(status));
    }

    /**
     * @brief Submit work, then run a callback on the main thread once the work is complete.
     *
     * The callback is delivered through a lock-free MPSC queue: whoever ran the work pushes, the frame
     * thread pops in processMainThreadCallbacks(). In a single-threaded build that is the same frame that
     * ran the work, later in the same drive.
     *
     * @param work    File IO, decode, etc. (a worker, or the frame that drains)
     * @param onDone  Executed on the main thread via processMainThreadCallbacks()
     *                Receives the result of `work`.
     * @return TaskHandle for the worker-side result.
     */
    template <typename Func, typename Callback>
    auto submitWithCallback(Func&& work, Callback&& onDone)
        -> TaskHandle<std::invoke_result_t<Func>>
    {
        using R = std::invoke_result_t<Func>;

        if (isShuttingDown()) {
            return TaskHandle<R>{};
        }

        auto status  = std::make_shared<std::atomic<ETaskStatus>>(ETaskStatus::Pending);
        auto promise = std::make_shared<std::promise<R>>();
        auto future  = promise->get_future().share();

        auto task = [this,
                     work   = std::forward<Func>(work),
                     onDone = std::forward<Callback>(onDone),
                     promise,
                     status]() mutable

        {
            status->store(ETaskStatus::Running, std::memory_order_release);
            try {
                if constexpr (std::is_void_v<R>) {
                    work();
                    promise->set_value();
                    // Lock-free push to main-thread callback queue
                    _mainThreadCallbacks.push([onDone = std::move(onDone)]() { onDone(); });
                }
                else {
                    R result = work();
                    promise->set_value(result);
                    // Lock-free push to main-thread callback queue
                    _mainThreadCallbacks.push(
                        [onDone = std::move(onDone), result = std::move(result)]() mutable {
                            onDone(std::move(result));
                        });
                }
                status->store(ETaskStatus::Completed, std::memory_order_release);
            }
            catch (...) {
                promise->set_exception(std::current_exception());
                status->store(ETaskStatus::Failed, std::memory_order_release);
            }
        };

        enqueue(std::move(task));

        return TaskHandle<R>(std::move(future), std::move(status));
    }

    /**
     * @brief Drive the executor, once per frame, on the thread that owns the frame.
     *
     * Multi-threaded: delivers the completion callbacks whose work a worker already finished.
     * Single-threaded: runs the queued work first, then delivers its callbacks -- this is the only
     * place work runs, so the frame loop is what executes it.
     *
     * @param maxCallbacks  Max callbacks to deliver per call (0 = all).
     */
    void processMainThreadCallbacks(uint32_t maxCallbacks = 0);

    /**
     * @brief Number of tasks that have not run yet (queued in the pool, or waiting for the frame loop).
     */
    [[nodiscard]] size_t pendingCount() const;

    /**
     * @brief Whether the queue is running.
     */
    [[nodiscard]] bool isRunning() const { return _running.load(std::memory_order_acquire); }

    /// True from `stop()` (or the destructor) on: `submit` drops work instead of enqueueing it.
    [[nodiscard]] static bool isShuttingDown();

  private:
    TaskQueue()  = default;

    /// Construct the model's file-static storage BEFORE this instance, so static destruction
    /// runs the instance's destructor (which joins the workers) before the storage holding
    /// them goes away. Without it, a pool constructed after the instance would be destroyed
    /// first and a still-joinable std::thread would call std::terminate at exit.
    static void ensureExecutorStorage();
    /// Stops the workers and marks the queue shut down, so a static destructor that still submits
    /// at exit is dropped instead of locking a queue that is already gone.
    ~TaskQueue();

    TaskQueue(const TaskQueue&)            = delete;
    TaskQueue& operator=(const TaskQueue&) = delete;

    /// Hand a task to this build's executor: a worker-visible queue, or the frame loop's pending FIFO.
    void enqueue(std::function<void()> task);

    /// Deliver the callbacks completed work pushed. Shared by both implementations.
    void deliverCallbacks(uint32_t maxCallbacks);

    /// `stop` without the log lines, for the destructor: by then the logger's own static state may be
    /// gone, and logging into it is what turns a process exit into SIGABRT.
    void stopImpl(bool bLog);

    /// One writer of the shutdown flag for both models; the destructor needs it before `stopImpl`.
    static void setShuttingDown(bool value) noexcept;

    std::atomic<bool>                 _running{false};

    // ── Main-thread callback queue (lock-free MPSC) ─────────────────────
    // Push from wherever the work ran (a worker, or the frame that ran it), pop on the frame thread.
    MPSCQueue<std::function<void()>> _mainThreadCallbacks;
};

template <typename T>
T TaskHandle<T>::get()
{
    if constexpr (!threading::kMultithreadingEnabled) {
        // One thread: "wait for it" has to mean "run what is queued", or it would park the only thread
        // that could ever complete this task. The multi-threaded model does not take this path -- its
        // workers are already running the work, and pumping callbacks here would deliver them outside
        // the frame.
        TaskQueue::get().processMainThreadCallbacks();
    }
    return _future.get();
}

} // namespace ya
