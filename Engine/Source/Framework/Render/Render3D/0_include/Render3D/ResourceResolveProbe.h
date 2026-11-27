#pragma once

#include "Core/Api.h"

#include <cstdint>

namespace ya
{

/// How many component views a resource-prepare pass walked to do derived
/// work. Steady state is zero: discovery is the scene edit funnel plus one
/// seed, and completions re-enter through callbacks. A debug consistency
/// audit is not derived work, so it does not call this. Tests assert the
/// counter does not grow with entity count once the seed has run.
///
/// Defined once in ResourceResolveProbe.cpp and exported: the writers live in
/// this library while the reader is the test binary, so a per-image static
/// would leave every test reading its own zero and asserting nothing.
YA_RENDER_3D_API uint64_t& resourceResolveComponentTouches();

inline void noteResourceResolveView()
{
    ++resourceResolveComponentTouches();
}

} // namespace ya
