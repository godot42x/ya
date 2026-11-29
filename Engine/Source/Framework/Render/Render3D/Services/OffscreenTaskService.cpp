#include "Render3D/Services/OffscreenTaskService.h"

#include "Render3D/Common/RenderRuntimeHostServices.h"

#include "Core/Profiling/Instrumentor.h"
#include "RHI/Core/CommandBuffer.h"
#include "RHI/Render.h"

namespace ya
{

void OffscreenTaskService::init(IRender* render)
{
    _render = render;
    if (!_render) {
        return;
    }

    std::vector<stdptr<CommandBuffer>> cmdBufs;
    _render->allocateCommandBuffers(1, cmdBufs);
    YA_CORE_ASSERT(!cmdBufs.empty(), "Failed to allocate offscreen command buffer");
    _commandBuffer = cmdBufs.back();

    // Completion tracking goes through the RHI's fence seam, so this service
    // does not need the backend's device handle to observe its own submission.
    _fence   = _render->createFence("OffscreenFence");
    _pending = false;

    if (!_fence) {
        // Silently submitting untracked work would leak the submitted jobs
        // forever; report that this device cannot host offscreen tasks instead.
        YA_CORE_ERROR("OffscreenTaskService: device provides no fence, offscreen tasks are disabled");
        _commandBuffer.reset();
        _render = nullptr;
    }
}

void OffscreenTaskService::shutdown()
{
    if (_pending && _fence && _render) {
        _render->waitFence(_fence);
        _pending = false;
    }

    if (!_submittedJobs.empty()) {
        finalizeCompletedJobs();
    }

    if (_fence && _render) {
        _render->destroyFence(_fence);
    }

    _submittedJobs.clear();
    _commandBuffer.reset();
    _fence   = nullptr;
    _pending = false;
    _render  = nullptr;
}

void OffscreenTaskService::tick(IOffscreenTaskScheduler& scheduler)
{
    YA_PROFILE_FUNCTION()
    if (!_render || !_commandBuffer) {
        return;
    }

    if (_pending && _fence) {
        _render->waitFence(_fence);
        _pending = false;
        finalizeCompletedJobs();
    }

    if (!scheduler.hasOffscreenTasks()) {
        return;
    }

    auto cmdBuf = _commandBuffer;
    cmdBuf->reset();
    if (!cmdBuf->begin()) {
        YA_CORE_ERROR("Failed to begin offscreen command buffer");
        return;
    }

    _submittedJobs.clear();
    scheduler.updateOffscreenTasks(cmdBuf.get(), &_submittedJobs);

    if (!cmdBuf->end()) {
        // The scheduler already filled _submittedJobs, but nothing reached the queue: without
        // this exit the jobs stay Recorded, their callers are never notified, and the next
        // tick clears them. The failure exit runs their onFinished instead.
        failSubmittedOffscreenJobs(_submittedJobs, "offscreen command buffer end() was refused");
        return;
    }

    _render->submitToQueue({cmdBuf->getHandle()}, {}, {}, _fence);
    _pending = true;
}

void OffscreenTaskService::finalizeCompletedJobs()
{
    ya::finalizeSubmittedOffscreenJobs(_submittedJobs);
}

} // namespace ya
