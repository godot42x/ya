#pragma once

#include "Core/Base.h"
#include "Render3D/Common/RenderRuntimeHostServices.h"

#include <deque>
#include <functional>
#include <memory>
#include <utility>
#include <vector>

namespace ya
{

class CommandBuffer;
struct OffscreenJobState;

struct TaskManager : public IOffscreenTaskScheduler
{
    std::deque<std::function<void()>> tasks;
    std::deque<std::pair<std::shared_ptr<OffscreenJobState>, std::function<void(CommandBuffer*)>>> offscreenTasks;

    /// Drops everything still queued. A queued job captures render resources (an offscreen job holds
    /// its render targets), so a queue that outlives the device releases them against a dead backend.
    void cancelPending()
    {
        tasks.clear();
        offscreenTasks.clear();
    }

    [[nodiscard]] bool hasTickTasks() const { return !tasks.empty(); }
    [[nodiscard]] bool hasOffscreenTasks() const { return !offscreenTasks.empty(); }

    void registerTickTask(std::function<void()> task)
    {
        tasks.push_back(std::move(task));
    }

    void enqueueOffscreenTask(const std::shared_ptr<OffscreenJobState>& job,
                              std::function<void(CommandBuffer*)> task)
    {
        offscreenTasks.emplace_back(job, std::move(task));
    }

    void update()
    {
        while (!tasks.empty()) {
            auto task = std::move(tasks.front());
            tasks.pop_front();
            task();
        }
    }

    void updateOffscreenTasks(CommandBuffer* cmdBuf,
                              std::vector<std::shared_ptr<OffscreenJobState>>* submittedJobs = nullptr)
    {
        while (!offscreenTasks.empty()) {
            auto [job, task] = std::move(offscreenTasks.front());
            offscreenTasks.pop_front();
            if (submittedJobs && job) {
                submittedJobs->push_back(job);
            }
            task(cmdBuf);
        }
    }
};

} // namespace ya
