#include "App/Kernel/AppKernel.h"

#include "Core/Log.h"
#include "Core/Os/InstanceRegistry.h"

#include <algorithm>
#include <chrono>
#include <thread>

namespace ya
{

namespace
{

/// The claim can be refused for several reasons; they differ only in which
/// fact is available to name (record with port, record without, pid from the
/// lock, or just the lock path). One message per fact, one place.
void reportInstanceConflict(const std::string&                 key,
                            const std::optional<Os::FInstanceRecord>& record,
                            uint32_t                         ownerPid)
{
    const std::filesystem::path lockPath = Os::ProcessLock::resolveLockPath(key);
    if (record && record->pid != 0 && record->controlPort != 0) {
        YA_CORE_ERROR("Refusing to start '{}': already running as pid {} (automation control "
                      "port {}). Attach to it instead of starting another one, or stop it "
                      "first.",
                      key,
                      record->pid,
                      record->controlPort);
    }
    else if (record && record->pid != 0) {
        YA_CORE_ERROR("Refusing to start '{}': already running as pid {}. Stop it first, or "
                      "use a different instance key.",
                      key,
                      record->pid);
    }
    else if (ownerPid != 0) {
        YA_CORE_ERROR("Refusing to start '{}': already running as pid {}. Stop it first, or "
                      "use a different instance key.",
                      key,
                      ownerPid);
    }
    else {
        YA_CORE_ERROR("Refusing to start '{}': another live process holds '{}'. Stop it "
                      "first, or use a different instance key.",
                      key,
                      lockPath.string());
    }
}

} // namespace

AppKernel::AppKernel(Config config, IAppLoopDelegate& delegate)
    : _config(config)
    , _delegate(delegate)
{
}

AppKernel::~AppKernel()
{
    endSession();
}

int AppKernel::run(const AppAutomationRunOptions& options)
{
    // The kernel owns the claim, so it also owns the record's lifetime: a record
    // describes a live instance, and the claim is what makes it live. The
    // product publishes the content (only it knows the project and the mode).
    // Order matters on both ends: the record goes out only after the claim is
    // won, and it is removed only after the claim is dropped -- a client that
    // reads the record in between finds a claim it cannot take.
    const std::string& instanceKey = _config.instanceRecord.key;
    if (!instanceKey.empty()) {
        uint32_t ownerPid = 0;
        if (!_instanceLock.tryAcquire(instanceKey, ownerPid)) {
            const auto record = Os::readInstanceRecord(instanceKey);
            reportInstanceConflict(instanceKey, record, ownerPid);
            return 1;
        }
        (void)Os::writeInstanceRecord(_config.instanceRecord);
    }

    // The claim is released by a guard declared BEFORE the session guard: later declarations are destroyed
    // first, so onShutdown() runs strictly before the claim is dropped and the record is removed. Doing
    // this by hand after the loop put shutdown AFTER the release -- a second instance could take the same
    // claim while this one was still shutting down, which is exactly what the claim exists to prevent.
    struct LockScope
    {
        AppKernel&         kernel;
        const std::string& key;
        bool               bHeld;
        LockScope(AppKernel& inKernel, const std::string& inKey, bool bInHeld)
            : kernel(inKernel), key(inKey), bHeld(bInHeld)
        {
        }
        ~LockScope()
        {
            if (!bHeld) {
                return;
            }
            kernel._instanceLock.release();
            if (!key.empty()) {
                (void)Os::removeInstanceRecord(key);
            }
        }
    } claim{*this, instanceKey, !instanceKey.empty()};
    // The session is a scope guard: whatever path leaves this function, the delegate is shut down exactly
    // once.
    struct SessionScope
    {
        AppKernel&                     kernel;
        const AppAutomationRunOptions& options;
        SessionScope(AppKernel& inKernel, const AppAutomationRunOptions& inOptions)
            : kernel(inKernel), options(inOptions)
        {
            kernel.beginSession(options);
        }
        ~SessionScope() { kernel.endSession(); }
    } scope{*this, options};

    using clock = std::chrono::steady_clock;
    auto last   = clock::now();
    int  result = 0;
    do {
        // Idle contract: a delegate with nothing to do must not spin, and the
        // time it spent waiting never lands in dt -- a wake-up does not look
        // like a long frame to animation.
        if (!_delegate.wantsContinuousTick()) {
            const auto   idleStart = clock::now();
            const double wake      = _delegate.nextWakeSeconds();
            const float  timeout   = wake > 0.0 ? static_cast<float>(wake) : -1.0f;
            const bool   blocked   = _config.eventSource && _config.eventSource->waitEvents(timeout);
            if (!blocked) {
                // Source cannot block (scripted / headless / no video): sleep
                // rather than free-run. Bounded so events still get serviced.
                const auto wait = timeout > 0.0f
                    ? std::chrono::duration_cast<std::chrono::milliseconds>(
                          std::chrono::duration<float>(timeout))
                    : std::chrono::milliseconds(1);
                std::this_thread::sleep_for(wait);
            }
            last += clock::now() - idleStart;
        }

        const auto now   = clock::now();
        const float dt   = std::max(0.0001f,
                                    std::chrono::duration<float>(now - last).count());
        last             = now;
        result           = advance(dt);
    } while (result == 0);

    // Both guards die here, session first (declared last): onShutdown, then the exit-reason line, then the
    // claim is dropped and the record removed.
    return 0;
}

void AppKernel::beginSession(const AppAutomationRunOptions& options)
{
    if (_bDelegateStarted) {
        return;
    }
    _runController.reset(options);
    _bExitReasonReported = false;
    _delegate.onInit();
    _bDelegateStarted = true;
}

void AppKernel::endSession()
{
    if (!_bDelegateStarted) {
        return;
    }
    _delegate.onShutdown();
    _bDelegateStarted = false;
    if (!_bExitReasonReported && _runController.getExitReason() != EAppAutomationExitReason::None) {
        _bExitReasonReported = true;
        YA_CORE_INFO("App loop exited: reason={} after {} frames, {:.1f}s",
                     getAutomationExitReasonName(_runController.getExitReason()),
                     _runController.getCompletedFrameCount(),
                     _runController.getElapsedSeconds());
    }
}

int AppKernel::advance(float dt)
{
    if (_config.eventSource) {
        _config.eventSource->pollEvents(
            [this](const Event& event) { _delegate.onEvent(event); });
    }

    _delegate.onTick(dt);

    _runController.markTickCompleted();
    if (_delegate.shouldClose()) {
        _runController.requestAppClose();
    }
    return _runController.shouldExit() ? 1 : 0;
}

} // namespace ya
