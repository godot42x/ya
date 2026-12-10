#pragma once

#include "IndexedTextureProfiles.h"

#include <cstdint>
#include <optional>

namespace ya::indexed_texture
{

/// Reserve all other reflected descriptors before choosing table capacity.
/// Vulkan maxDescriptorSet* is pipeline-wide: set*/combined* usage must sum
/// OTHER DESCRIPTORS ACROSS ALL SETS, not just the table set. GL stage limits
/// describe FRAGMENT sampling; vertex-stage use must query its own stage limits.
/// Capacity is a program layout choice, never a record-time toggle.
struct Usage
{
    uint32_t stageSamplers      = 0;
    uint32_t stageSampledImages = 0;
    uint32_t stageResources     = 0;
    uint32_t setSamplers        = 0;
    uint32_t setSampledImages   = 0;
    uint32_t combinedSamplers   = 0;
};

struct Capabilities
{
    bool     nonUniformSupported   = false;
    bool     nonUniformEnabled     = false;
    uint32_t maxStageSamplers      = 0;
    uint32_t maxStageSampledImages = 0;
    uint32_t maxStageResources     = 0;
    uint32_t maxSetSamplers        = 0;
    uint32_t maxSetSampledImages   = 0;
    uint32_t maxCombinedSamplers   = 0;

    [[nodiscard]] bool supports(Profile profile, Usage other = {}) const
    {
        const ProfileInfo& metadata = info(profile);
        if (metadata.nonUniform && !nonUniformEnabled) {
            return false;
        }
        const uint64_t n = metadata.capacity;
        return n + other.stageSamplers <= maxStageSamplers &&
               n + other.stageSampledImages <= maxStageSampledImages &&
               n + other.stageResources <= maxStageResources &&
               n + other.setSamplers <= maxSetSamplers &&
               n + other.setSampledImages <= maxSetSampledImages &&
               n + other.combinedSamplers <= maxCombinedSamplers;
    }

    [[nodiscard]] std::optional<Profile> select(Usage other = {}) const
    {
        for (const ProfileInfo& metadata : kProfiles) {
            if (supports(metadata.profile, other)) {
                return metadata.profile;
            }
        }
        return std::nullopt;
    }
};

/// The table a device affords: the largest LEGAL profile, and the capacity that
/// goes with it.
///
/// One derivation, because three things must agree on the number: the table
/// binding's descriptorCount, the generated helper's YA_INDEXED_TEXTURE_CAPACITY,
/// and the batch planner's capacity. An empty profile means the device cannot
/// afford even one slot: callers name that and draw nothing rather than binding a
/// table the program does not have.
struct TableLayout
{
    std::optional<Profile> profile;
    uint32_t               capacity = 0;

    [[nodiscard]] explicit operator bool() const { return profile.has_value(); }
};

[[nodiscard]] inline TableLayout selectTableLayout(const Capabilities& capabilities, Usage other = {})
{
    const std::optional<Profile> profile = capabilities.select(other);
    return TableLayout{.profile = profile, .capacity = profile ? info(*profile).capacity : 0u};
}

} // namespace ya::indexed_texture
