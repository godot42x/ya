#pragma once

#include "Render3D/SceneRenderData.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <span>

namespace ya
{

/// One light the View's shadow budget chooses among. `stableKey` is the scene's
/// own ordering key for the light (the entity id today), so the same scene
/// answers the same selection every frame regardless of how the ECS iterated
/// this tick -- the budget must not pick a different lamp each frame.
struct PointShadowCandidate
{
    uint32_t lightInstanceIndex = 0;
    uint32_t stableKey          = 0;
    bool     bCastsShadow       = true;
};

/// Decide which lights cast shadows for this View: authored casters only, in
/// the scene's key order, capped by the View's budget. Pure, and the candidate
/// order is never the answer.
[[nodiscard]] inline PointShadowSelection selectShadowedPointLights(std::span<const PointShadowCandidate> candidates,
                                                                    uint32_t budget)
{
    PointShadowSelection selection{};
    if (budget == 0 || candidates.empty()) {
        return selection;
    }

    struct Entry
    {
        uint32_t stableKey = 0;
        uint32_t index     = 0;
    };
    std::array<Entry, PointShadowSelection::kCapacity> entries{};
    uint32_t                                           entryCount = 0;
    for (const PointShadowCandidate& candidate : candidates) {
        if (!candidate.bCastsShadow) {
            continue;
        }
        if (entryCount < PointShadowSelection::kCapacity) {
            entries[entryCount++] = Entry{.stableKey = candidate.stableKey, .index = candidate.lightInstanceIndex};
        }
    }
    if (entryCount == 0) {
        return selection;
    }

    std::sort(entries.begin(), entries.begin() + entryCount, [](const Entry& a, const Entry& b) {
        return a.stableKey != b.stableKey ? a.stableKey < b.stableKey : a.index < b.index;
    });

    selection.count = std::min<uint32_t>(budget, entryCount);
    for (uint32_t slot = 0; slot < selection.count; ++slot) {
        selection.lightInstanceIndices[slot] = entries[slot].index;
    }
    return selection;
}

} // namespace ya
