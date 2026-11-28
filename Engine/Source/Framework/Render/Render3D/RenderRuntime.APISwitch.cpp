#include "Render3D/RenderRuntime.h"

#include "Core/Log.h"
#include "RHI/Core/CommandBuffer.h"
#include "RHI/Core/RenderSurfaceContext.h"
#include "RHI/NativeWindow.h"
#include "RHI/Render.h"

namespace ya
{

bool RenderRuntime::canSwitchRenderAPI(ERenderAPI::T api) const
{
    // Two independent halves, both required:
    //  - this build compiles the backend (the device can exist at all);
    //  - the host's window already presents it (its platform flags were fixed
    //    when the window was created, so a device for another backend would
    //    have no surface to present through).
    return IRender::isRenderAPIAvailable(api) && api == _windowRenderAPI;
}

void RenderRuntime::requestAPIChange(ERenderAPI::T api)
{
    if (api == currentRenderAPI) {
        // Naming the backend already running cancels a staged change; it is
        // not a switch.
        _pendingRenderAPI = ERenderAPI::None;
        return;
    }
    if (!IRender::isRenderAPIAvailable(api)) {
        YA_CORE_WARN("requestAPIChange: {} is not a backend this build compiles; request ignored",
                     ERenderAPI::getName(api));
        return;
    }
    if (api != _windowRenderAPI) {
        // Not a capability gap but an ownership one: only the host can rebuild
        // its window for the target, and it must say so before the switch is
        // staged (the platform flags are fixed at creation).
        YA_CORE_WARN("requestAPIChange: the host's window was created for {} and cannot present {}; "
                     "the host must rebuild the window and call setWindowRenderAPI first",
                     ERenderAPI::getName(_windowRenderAPI),
                     ERenderAPI::getName(api));
        return;
    }

    YA_CORE_INFO("requestAPIChange: {} -> {} staged for the next frame boundary",
                 ERenderAPI::getName(currentRenderAPI),
                 ERenderAPI::getName(api));
    _pendingRenderAPI = api;
}

bool RenderRuntime::hasOpenFrameRecording() const
{
    // The recordings themselves are the state; a separate "frame is open" flag
    // would be a second copy of it that could disagree. A finished recording is
    // not open work: its command buffer is sealed and the flight is waiting for
    // its fence, which a device teardown drains anyway.
    for (uint32_t slot = 0; slot < MAX_FLIGHTS_IN_FLIGHT; ++slot) {
        if (const FrameRecording* recording = _submissions.get(slot)) {
            if (recording->isRecording()) {
                return true;
            }
        }
    }
    return false;
}

bool RenderRuntime::applyPendingAPISwitchNow()
{
    if (_pendingRenderAPI == ERenderAPI::None || _pendingRenderAPI == currentRenderAPI) {
        _pendingRenderAPI = ERenderAPI::None;
        return false;
    }

    // The frame boundary is the whole point of the staging: a switch destroys
    // the device every open recording names. Refusing here keeps the request
    // staged instead of dropping it, so a caller that applies too early (or a
    // request made from inside a recording) is reported rather than silently
    // ignored.
    if (hasOpenFrameRecording()) {
        YA_CORE_ERROR("applyPendingAPISwitchNow: a frame is being recorded; {} -> {} stays staged until the boundary",
                      ERenderAPI::getName(currentRenderAPI),
                      ERenderAPI::getName(_pendingRenderAPI));
        return false;
    }
    return applyPendingAPIChange();
}

bool RenderRuntime::applyPendingAPIChange()
{
    const ERenderAPI::T oldAPI = currentRenderAPI;
    const ERenderAPI::T newAPI = _pendingRenderAPI;

    // A request staged by any other means still passes the same two gates: a
    // backend this build cannot create, or one the host's window cannot
    // present, must never cost the caller the working device.
    if (!canSwitchRenderAPI(newAPI)) {
        YA_CORE_ERROR("applyPendingAPIChange: {} is not usable through this host's window; keeping {}",
                      ERenderAPI::getName(newAPI),
                      ERenderAPI::getName(oldAPI));
        _pendingRenderAPI = ERenderAPI::None;
        return false;
    }

    YA_CORE_INFO("=== Beginning RHI switch: {} -> {} ===",
                 ERenderAPI::getName(oldAPI),
                 ERenderAPI::getName(newAPI));

    // This runs at the frame boundary, before anything is recording, so
    // draining the device once is what makes every GPU object safe to destroy:
    // the last submitted frame, and every flight behind it, has finished.
    if (_render) {
        _render->waitIdle();
    }

    // One teardown order, shared with shutdown(): everything outside the
    // backend lets go first, then the backend itself. A switch is a teardown
    // followed by a rebuild and must not invent its own sequence.
    releaseDeviceBoundState();
    destroyRenderBackend();

    InitDesc desc = _savedInitDesc;
    desc.renderAPI    = newAPI;
    currentRenderAPI  = newAPI;
    _pendingRenderAPI = ERenderAPI::None;
    if (createDeviceServices(desc)) {
        _savedInitDesc.renderAPI = newAPI;
        YA_CORE_INFO("=== RHI switch complete: {} -> {} ===",
                     ERenderAPI::getName(oldAPI),
                     ERenderAPI::getName(newAPI));
        return true;
    }

    // A half-built attempt must not be the starting point for the next one:
    // createDeviceServices registers teardown entries as it goes, so a failed
    // attempt leaves live state that a retry would initialise a second time.
    releaseDeviceBoundState();
    destroyRenderBackend();
    YA_CORE_ERROR("RHI switch to {} failed; restoring {}",
                  ERenderAPI::getName(newAPI),
                  ERenderAPI::getName(oldAPI));
    desc.renderAPI   = oldAPI;
    currentRenderAPI = oldAPI;
    if (createDeviceServices(desc)) {
        YA_CORE_WARN("Restored {} after the failed switch", ERenderAPI::getName(oldAPI));
        return false;
    }
    YA_CORE_ERROR("Failed to restore {}: this runtime has no render device left",
                  ERenderAPI::getName(oldAPI));
    return false;
}

IRenderSurfaceContext* RenderRuntime::startupSurfaceContext() const
{
    // The device owns surface contexts, so this asks it every time instead of
    // caching a pointer that a switch would have destroyed.
    return (_render && _startupWindow) ? _render->findSurface(*_startupWindow) : nullptr;
}

} // namespace ya
