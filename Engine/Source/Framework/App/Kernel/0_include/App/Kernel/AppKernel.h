#pragma once

// Single native app loop, shared by game engine / game / GUI app / headless
// tools / dedicated servers. The kernel owns ONLY: event pump, frame timing,
// delegate ticks, and the shared exit/automation policy. It knows nothing
// about presentation: a frame sink is optional and injected by the product
// line, so a CLI or server simply runs with a null sink.

#include "Core/Api.h"
#include "App/Control/AutomationRun.h"
#include "Core/Common/Types.h"
#include "Core/Event.h"
#include "Core/Os/InstanceRegistry.h"
#include "Core/Os/OsProcessLock.h"

#include <functional>
#include <string>
#include <vector>

namespace ya
{

/// Produces native/scripted events for the loop. Null = no input (headless).
struct IAppEventSource
{
    virtual ~IAppEventSource() = default;
    virtual void pollEvents(const std::function<void(const Event&)>& emit) = 0;
    /// Block until an event or the timeout (negative waits forever). True means
    /// the source blocked, timeout included; false means it cannot block and
    /// the kernel sleeps instead. Default false keeps scripted/headless sources
    /// unchanged.
    virtual bool waitEvents(float /*timeoutSeconds*/) { return false; }
};

/// Product-line logic injected into the single loop.
struct IAppLoopDelegate
{
    virtual ~IAppLoopDelegate() = default;
    virtual void onInit()               = 0;
    virtual void onEvent(const Event&)  = 0;
    virtual void onTick(float dt)       = 0;
    virtual void onShutdown()           = 0;
    virtual bool shouldClose() const { return false; }
    /// Default true preserves the free-running loop every existing host uses.
    virtual bool wantsContinuousTick() const { return true; }
    /// Only consulted when wantsContinuousTick() is false; <= 0 means wait
    /// until an event wakes the loop.
    virtual double nextWakeSeconds() const { return 0.0; }
};

class YA_APP_KERNEL_API AppKernel
{
public:
    struct Config
    {
        IAppEventSource* eventSource = nullptr;

        /// The one-instance identity. The product line fills it in (a project
        /// path, a scenario name), because only it knows which two runs would
        /// actually collide. An empty `record.key` disables the rule. While the
        /// key is held, run() refuses a second start instead of piling up (the
        /// loser of that race is normally invisible: it cannot report anything
        /// and looks alive while doing nothing), publishes the record so tools
        /// can attach instead of launching another run, and removes the record
        /// on shutdown.
        Os::FInstanceRecord instanceRecord;
    };

    AppKernel(Config config, IAppLoopDelegate& delegate);
    ~AppKernel();

    /// Run until delegate close / exit policy. Calls onInit/onShutdown.
    int run(const AppAutomationRunOptions& options = {});

    /// The three stages `run()` is made of, so a host that owns its own clock can drive the same path.
    ///
    /// The instance lock, the instance record and the event source stay inside run(): they are native host
    /// services (a browser has no same-machine instance to claim, and no blocking wait to block on). What
    /// these three expose is the part that must be identical everywhere: initialize, advance exactly one
    /// frame, shut down.
    ///
    /// `dt` is provided by the CALLER: on the native path it comes from the steady clock in run(), on a web
    /// path from the animation frame timestamp. ONE advance is ONE frame -- markTickCompleted() and the host
    /// tick counter live inside it, so a host must call it exactly once per presented frame, never twice.
    ///
    /// Blocking: the native path may sleep (FPS pacing, idle wait) and waitEvents() may block; both are host
    /// capabilities and neither is part of this contract. A host that cannot block must disable the FPS limit
    /// and use an event source whose waitEvents() returns false -- that return value is the contract for
    /// "I did not block".
    ///
    /// endSession() is idempotent, and run() ends the session through a scope guard, so no early return can
    /// skip it.
    void beginSession(const AppAutomationRunOptions& options = {});
    int  advance(float dt);
    void endSession();

private:
    Config            _config;
    IAppLoopDelegate& _delegate;
    AppAutomationRunController _runController;
    bool _bDelegateStarted = false;
    bool _bExitReasonReported = false;
    Os::ProcessLock _instanceLock;
};

} // namespace ya
