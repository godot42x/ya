#pragma once

#include "RHI/Core/ImageResource.h"

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace ya
{

struct IRender;
class CommandBuffer;
struct OffscreenJobState;

/// Low-level offscreen render-task contract. The Host implements enqueue
/// (through its task manager); render features only depend on this contract,
/// never on Host types.
struct OffscreenJobQueueService
{
    std::function<void(const std::shared_ptr<OffscreenJobState>&, std::function<void(CommandBuffer*)>)> enqueue;
};

/// Queue a job through the injected queue service (output-image creation +
/// record callback with keep-alive bookkeeping). Implementation lives in the
/// RHI layer; the Host only provides the enqueue sink.
YA_RHI_API void queueOffscreenJob(const OffscreenJobQueueService& queueService, IRender* render, const std::shared_ptr<OffscreenJobState>& job);

/// Cancel a queued/pending offscreen job and retire its GPU resources.
YA_RHI_API void cancelOffscreenJob(std::shared_ptr<OffscreenJobState>& job);

struct OffscreenJobResult
{
    std::shared_ptr<ImageResource>      outputImage        = nullptr;
    std::vector<RetainedResource>       retainedResources;
};

enum class EOffscreenJobPhase : uint8_t
{
    Pending = 0,
    Queued,
    Recorded,
    GpuCompleted,
    Failed,
    Cancelled,
};

struct OffscreenJobState
{
    using CreateOutputFn = std::function<std::shared_ptr<ImageResource>(IRender* render)>;
    using ExecuteFn      = std::function<bool(CommandBuffer* cmdBuf, ImageResource* output)>;

    std::string    debugName;
    CreateOutputFn createOutputFn;
    ExecuteFn      executeFn;

    std::shared_ptr<OffscreenJobResult> result     = std::make_shared<OffscreenJobResult>();
    EOffscreenJobPhase                  phase      = EOffscreenJobPhase::Pending;
    bool                                bCancelled = false;
    /// Game-thread notification once finalize promotes a recorded job to
    /// GpuCompleted, or drops a failed one. The callback only enqueues work.
    std::function<void()>               onFinished;

    [[nodiscard]] bool isReadyToQueue() const
    {
        return executeFn && phase == EOffscreenJobPhase::Pending;
    }

    [[nodiscard]] bool isGpuCompleted() const { return phase == EOffscreenJobPhase::GpuCompleted; }
    [[nodiscard]] bool hasFailed() const { return phase == EOffscreenJobPhase::Failed; }
};

inline void finalizeSubmittedOffscreenJobs(std::vector<std::shared_ptr<OffscreenJobState>>& jobs)
{
    std::vector<std::function<void()>> finished;
    finished.reserve(jobs.size());
    for (auto& job : jobs) {
        if (!job) {
            continue;
        }

        if (job->phase == EOffscreenJobPhase::Recorded) {
            job->phase = EOffscreenJobPhase::GpuCompleted;
        }
        // Recorded jobs just became GpuCompleted. A record that failed is
        // already Failed and will not be polled again, so it notifies here too.
        if (job->onFinished &&
            (job->phase == EOffscreenJobPhase::GpuCompleted ||
             job->phase == EOffscreenJobPhase::Failed)) {
            finished.push_back(job->onFinished);
        }
    }
    jobs.clear();
    for (auto& callback : finished) {
        callback();
    }
}


/// The symmetric exit to finalizeSubmittedOffscreenJobs: a recording that never became a
/// submission has no fence to wait on, so its jobs fail here instead of staying Recorded
/// until the next call drops them -- and each caller's onFinished runs exactly once.
/// A cancelled job keeps its phase: cancellation has its own exit and its caller was
/// already notified. The reason names the device step that refused the work in the log line.
inline void failSubmittedOffscreenJobs(std::vector<std::shared_ptr<OffscreenJobState>>& jobs, std::string_view reason)
{
    std::string names;
    size_t      failedCount = 0;
    for (const auto& job : jobs) {
        if (!job || job->phase == EOffscreenJobPhase::Cancelled) {
            continue;
        }
        if (!names.empty()) {
            names += ", ";
        }
        names += job->debugName.empty() ? "<unnamed>" : job->debugName;
        ++failedCount;
    }
    if (failedCount != 0) {
        YA_CORE_ERROR("failed {} submitted offscreen job(s) [{}]: {}", failedCount, names, reason);
    }

    std::vector<std::function<void()>> finished;
    finished.reserve(jobs.size());
    for (auto& job : jobs) {
        if (!job || job->phase == EOffscreenJobPhase::Cancelled) {
            continue;
        }
        job->phase = EOffscreenJobPhase::Failed;
        if (job->onFinished) {
            finished.push_back(job->onFinished);
        }
    }
    jobs.clear();
    for (auto& callback : finished) {
        callback();
    }
}

} // namespace ya
