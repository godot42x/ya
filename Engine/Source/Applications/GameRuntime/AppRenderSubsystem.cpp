#include "GameRuntime/AppRenderSubsystem.h"

#include "GameRuntime/AppRenderState.h"
#include "GameRuntime/Render/AppRenderCoordinator.h"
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

RenderRuntime* AppRenderSubsystem::runtime()
{
    return _runtime.get();
}

const RenderRuntime* AppRenderSubsystem::runtime() const
{
    return _runtime.get();
}

RenderRuntime* AppRenderSubsystem::createRuntime()
{
    if (!_runtime) {
        _runtime = std::make_unique<RenderRuntime>();
    }
    return _runtime.get();
}

AppRenderCoordinator* AppRenderSubsystem::coordinator()
{
    return _coordinator.get();
}

const AppRenderCoordinator* AppRenderSubsystem::coordinator() const
{
    return _coordinator.get();
}

AppRenderCoordinator* AppRenderSubsystem::createCoordinator()
{
    if (!_coordinator && _runtime) {
        _coordinator = std::make_unique<AppRenderCoordinator>(*_runtime);
    }
    return _coordinator.get();
}

void AppRenderSubsystem::shutdown(bool bRenderAlreadyIdle)
{
    // Coordinator first: it records through the device.
    _coordinator.reset();
    if (_runtime) {
        _runtime->shutdown(bRenderAlreadyIdle);
        _runtime.reset();
    }
}

} // namespace ya
