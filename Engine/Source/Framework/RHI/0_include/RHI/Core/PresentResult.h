#pragma once

#include <cstdint>
#include <string>
#include <utility>

namespace ya
{

/// What one surface's present actually did.
///
/// `Suboptimal` and `OutOfDate` are different facts: Suboptimal DID present and asked for a recreate;
/// OutOfDate did NOT present and asked for a recreate. `NotAttempted` is not a failure -- the surface had
/// no acquisition (minimized, zero extent, or a window that is not presentable), and a caller that reads
/// only a bool cannot tell that apart from a present that ran and failed.
enum class EPresentOutcome : uint8_t
{
    NotAttempted,
    Presented,
    Suboptimal,
    OutOfDate,
    Failed,
};

struct FPresentResult
{
    EPresentOutcome outcome      = EPresentOutcome::NotAttempted;
    int32_t         nativeResult = 0;
    std::string     reason;

    [[nodiscard]] bool isPresented() const
    {
        return outcome == EPresentOutcome::Presented || outcome == EPresentOutcome::Suboptimal;
    }
    [[nodiscard]] bool wantsRecreate() const
    {
        return outcome == EPresentOutcome::Suboptimal || outcome == EPresentOutcome::OutOfDate;
    }

    static FPresentResult NotAttemptedResult(std::string reason = {})
    {
        return FPresentResult{.outcome = EPresentOutcome::NotAttempted, .reason = std::move(reason)};
    }
    /// A present that did not happen because the surface must be rebuilt, and that did NOT ask the
    /// driver anything: the native result is not a driver return code here, so it is not carried.
    static FPresentResult OutOfDateResult(std::string reason)
    {
        return FPresentResult{.outcome = EPresentOutcome::OutOfDate, .reason = std::move(reason)};
    }
    static FPresentResult PresentedResult(std::string reason = {})
    {
        return FPresentResult{.outcome = EPresentOutcome::Presented, .reason = std::move(reason)};
    }
    static FPresentResult Native(EPresentOutcome outcome, int32_t nativeResult, std::string reason)
    {
        return FPresentResult{.outcome = outcome, .nativeResult = nativeResult, .reason = std::move(reason)};
    }
};

} // namespace ya
