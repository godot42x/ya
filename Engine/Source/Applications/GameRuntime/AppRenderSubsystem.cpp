#include "GameRuntime/AppRenderSubsystem.h"

#include "GameRuntime/AppRenderState.h"
#include "GameRuntime/Render/RuntimeRenderContext.h"
#include "Render3D/RenderRuntime.h"

namespace ya
{

AppRenderSubsystem::AppRenderSubsystem()
    : _state(std::make_unique<AppRenderState>())
{
}

AppRenderSubsystem::~AppRenderSubsystem()
{
    // The owner is the last resort for the teardown order: a caller that never
    // reached `shutdown` still gets the coordinator destroyed before the device.
    shutdown(/*bRenderAlreadyIdle=*/true);
}

AppRenderState& AppRenderSubsystem::state()
{
    return *_state;
}

const AppRenderState& AppRenderSubsystem::state() const
{
    return *_state;
}

RenderRuntime* AppRenderSubsystem::device()
{
    return _device.get();
}

const RenderRuntime* AppRenderSubsystem::device() const
{
    return _device.get();
}

RenderRuntime* AppRenderSubsystem::createDevice()
{
    if (!_device) {
        _device = std::make_unique<RenderRuntime>();
    }
    return _device.get();
}

RuntimeRenderContext* AppRenderSubsystem::coordinator()
{
    return _coordinator.get();
}

const RuntimeRenderContext* AppRenderSubsystem::coordinator() const
{
    return _coordinator.get();
}

RuntimeRenderContext* AppRenderSubsystem::createCoordinator()
{
    if (!_coordinator && _device) {
        _coordinator = std::make_unique<RuntimeRenderContext>(*_device);
    }
    return _coordinator.get();
}

void AppRenderSubsystem::shutdown(bool bRenderAlreadyIdle)
{
    // Coordinator first: it records through the device.
    _coordinator.reset();
    if (_device) {
        _device->shutdown(bRenderAlreadyIdle);
        _device.reset();
    }
}

} // namespace ya
