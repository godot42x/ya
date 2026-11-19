#pragma once

#include "Core/Api.h"

#include <memory>

namespace ya
{

struct AppRenderState;
struct RenderRuntime;
class RuntimeRenderContext;

/// The app's render lifecycle root: owns AppRenderState, RenderRuntime and the
/// frame coordinator, and decides create/destroy order; nothing else owns render
/// objects, and AppRenderServices only borrows this.
class YA_GAME_RUNTIME_API AppRenderSubsystem
{
  public:
    AppRenderSubsystem();
    ~AppRenderSubsystem();

    AppRenderSubsystem(const AppRenderSubsystem&)            = delete;
    AppRenderSubsystem& operator=(const AppRenderSubsystem&) = delete;

    /// The host's render settings and registrations. Exists from construction:
    /// settings are read on paths that run before any device does.
    [[nodiscard]] AppRenderState&       state();
    [[nodiscard]] const AppRenderState& state() const;

    /// The current render implementation. Null until `createDevice`, and null
    /// again after `shutdown`: "no renderer yet" is a normal answer on the
    /// startup and teardown paths, not an assertion failure.
    [[nodiscard]] RenderRuntime*       device();
    [[nodiscard]] const RenderRuntime* device() const;

    /// Creates the render implementation. The caller then initialises it with
    /// its own `InitDesc`: what a device is built with -- the window whose
    /// startup surface it presents, the host services it calls back into -- is
    /// the app's statement, not this owner's.
    RenderRuntime* createDevice();

    /// The app's frame coordinator: the order one product frame is recorded in.
    /// Created with the device and destroyed before it, because it records
    /// through it. Null before `createCoordinator` and after `shutdown`.
    [[nodiscard]] RuntimeRenderContext*       coordinator();
    [[nodiscard]] const RuntimeRenderContext* coordinator() const;

    /// Creates the coordinator over the device that exists now; returns null
    /// when there is no device. Repeated calls do not mint a second coordinator.
    RuntimeRenderContext* createCoordinator();

    /// Destroys the coordinator, shuts the device down and destroys it -- in
    /// that order, because the coordinator records through the device and cannot
    /// outlive it. `bRenderAlreadyIdle` is the caller's statement that no frame
    /// is in flight through it (the app drains before teardown).
    ///
    /// Safe when neither exists, which is the ordinary "startup failed early"
    /// path.
    void shutdown(bool bRenderAlreadyIdle = false);

  private:
    /// Declaration order is the teardown order (reverse destruction): the
    /// coordinator goes before the device, and the device before the state the
    /// frame path reads.
    std::unique_ptr<AppRenderState>       _state;
    std::unique_ptr<RenderRuntime>             _device;
    std::unique_ptr<RuntimeRenderContext> _coordinator;
};

} // namespace ya
