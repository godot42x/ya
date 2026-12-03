#pragma once

#include <algorithm>

namespace ya
{

/// Longest delta a single tick may advance by. A stall — a first-use upload, a pipeline
/// compile — must not become an animation jump.
inline constexpr float kMaxTickDeltaSeconds = 0.1f;

/// The one place a tick's delta is decided.
///
/// Upstream code may measure the frame span, pace the loop, or sample for a benchmark; only
/// this decides what the tick simulates. A pinned `fixedDelta` wins over all of them, which is
/// what makes a capture reproducible: the frame number decides the time, not the wall clock.
[[nodiscard]] inline float resolveTickDelta(float measured, float fixedDelta,
                                             float maxDelta = kMaxTickDeltaSeconds)
{
    if (fixedDelta > 0.0f) {
        return fixedDelta;
    }
    return std::clamp(measured, 0.0f, maxDelta);
}

} // namespace ya