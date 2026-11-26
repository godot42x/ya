#pragma once

#include "Core/Reflection/Reflection.h"
#include "RHI/RenderDefines.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <string>
#include <string_view>

namespace ya
{

// ═══════════════════════════════════════════════════════════════════════════
// Shadow Quality Presets
// ═══════════════════════════════════════════════════════════════════════════

namespace EShadowQuality
{
enum T : uint32_t
{
    Off    = 0,
    Low    = 1,
    Medium = 2,
    High   = 3,
    Ultra  = 4,
};
} // namespace EShadowQuality

namespace EShadowFilter
{
enum T : uint32_t
{
    Hard     = 0, // one tap: compare and go, aliased edges
    PCF_Low  = 1, // 3x3 taps around the sample (9 compares)
    PCF_High = 2, // 5x5 taps around the sample (25 compares)
};
} // namespace EShadowFilter

// ═══════════════════════════════════════════════════════════════════════════
// ShadowSettings — authoritative shadow configuration (owned by App layer)
//
// The game/app layer writes these settings; the render pipeline reads them
// each frame to drive the shadow system. Individual stages never store
// independent shadow config — they receive it from the pipeline.
// ═══════════════════════════════════════════════════════════════════════════

struct ShadowSettings
{
    EShadowQuality::T quality = EShadowQuality::Medium;

    // Resolution of shadow map atlas (per face/layer)
    uint32_t resolution = 1024;

    // Directional light shadow
    bool     directionalEnabled   = true;
    float    directionalDistance  = 50.0f; // max shadow distance from camera
    uint32_t directionalCascades  = 1;     // 1 = legacy single map, 2..4 = CSM
    bool     directionalStableFit = true;
    std::array<float, MAX_DIRECTIONAL_CASCADES - 1> directionalCascadeSplitRatios{0.02f, 0.1f, 0.5f};

    // Point light shadow
    bool     pointLightEnabled             = true;
    bool     pointLightUseIndirect         = false;
    bool     pointLightIndirectCullEnabled = true;
    uint32_t maxPointLightShadows          = 1; // how many point lights get shadows

    // Filtering. Independent of the quality preset on purpose: a preset scales
    // resolution, cascades and budget, while softness is its own switch. A
    // preset that also rewrote the filter turned the picker into a value that
    // silently reverted the player's choice.
    EShadowFilter::T filter = EShadowFilter::Hard;

    // Bias
    //
    // Two bias contracts, because the two shadow kinds do not share a depth
    // window: the point/spot maps are one light at a time and keep the classic
    // normalised depth bias, while the directional cascades cover the casters'
    // whole extent and are biased in texels of their own cascade. A single value
    // for both is what made the directional term vanish once the depth window
    // grew to the casters (0.0005 over a 200-unit window is nothing).
    float bias       = 0.0005f;
    float normalBiasTexels = 0.05f;
    /// Directional cascade depth bias, in texels of that cascade. Converted to a
    /// fraction of the cascade's depth window by the shader, so the same value
    /// keeps the same meaning at every cascade and every window size.
    float directionalBiasTexels = 2.0f;

    // ─── Helpers ─────────────────────────────────────────────────────

    [[nodiscard]] bool isEnabled() const { return quality != EShadowQuality::Off; }

    [[nodiscard]] uint32_t getEffectivePointLightCount() const
    {
        if (!isEnabled() || !pointLightEnabled) return 0;
        return std::min(maxPointLightShadows, static_cast<uint32_t>(MAX_POINT_LIGHTS));
    }

    [[nodiscard]] uint32_t getEffectiveDirectionalCascadeCount() const
    {
        if (!isEnabled() || !directionalEnabled) return 0;
        return std::clamp(directionalCascades,
                          1u,
                          static_cast<uint32_t>(MAX_DIRECTIONAL_CASCADES));
    }

    void resetDirectionalCascadeSplitRatios()
    {
        switch (std::clamp(directionalCascades, 1u, static_cast<uint32_t>(MAX_DIRECTIONAL_CASCADES))) {
        case 2:
            directionalCascadeSplitRatios = {0.1f, 0.35f, 0.7f};
            break;
        case 3:
            directionalCascadeSplitRatios = {0.05f, 0.25f, 0.65f};
            break;
        case 4:
            directionalCascadeSplitRatios = {0.02f, 0.1f, 0.5f};
            break;
        default:
            directionalCascadeSplitRatios = {0.1f, 0.3f, 0.6f};
            break;
        }
    }

    void sanitizeDirectionalCascadeSplitRatios()
    {
        constexpr float MIN_SPLIT_GAP = 0.001f;
        float previous = 0.0f;
        for (uint32_t splitIndex = 0; splitIndex < directionalCascadeSplitRatios.size(); ++splitIndex) {
            const float maximum = 1.0f - MIN_SPLIT_GAP * static_cast<float>(directionalCascadeSplitRatios.size() - splitIndex);
            directionalCascadeSplitRatios[splitIndex] = std::clamp(
                directionalCascadeSplitRatios[splitIndex], previous + MIN_SPLIT_GAP, maximum);
            previous = directionalCascadeSplitRatios[splitIndex];
        }
    }

    void applyQualityPreset(EShadowQuality::T q)
    {
        const ShadowSettings preset = fromQuality(q);
        quality                     = q;
        resolution                  = preset.resolution;
        directionalEnabled          = preset.directionalEnabled;
        directionalCascades         = preset.directionalCascades;
        directionalStableFit        = preset.directionalStableFit;
        directionalCascadeSplitRatios = preset.directionalCascadeSplitRatios;
        pointLightEnabled           = preset.pointLightEnabled;
        maxPointLightShadows        = preset.maxPointLightShadows;
    }

    // ─── Presets ─────────────────────────────────────────────────────

    static ShadowSettings fromQuality(EShadowQuality::T q)
    {
        ShadowSettings s;
        s.quality = q;
        switch (q) {
        case EShadowQuality::Off:
            s.resolution           = 0;
            s.directionalEnabled   = false;
            s.directionalCascades  = 0;
            s.directionalStableFit = true;
            s.pointLightEnabled    = false;
            s.maxPointLightShadows = 0;
            break;
        case EShadowQuality::Low:
            s.resolution           = 512;
            s.directionalCascades  = 1;
            s.directionalStableFit = true;
            s.pointLightEnabled    = true;
            s.maxPointLightShadows = 1;
            break;
        case EShadowQuality::Medium:
            s.resolution           = 1024;
            s.directionalCascades  = 1;
            s.directionalStableFit = true;
            s.pointLightEnabled    = true;
            s.maxPointLightShadows = 1;
            break;
        case EShadowQuality::High:
            s.resolution           = 2048;
            s.directionalCascades  = 2;
            s.directionalStableFit = true;
            s.pointLightEnabled    = true;
            s.maxPointLightShadows = 4;
            break;
        case EShadowQuality::Ultra:
            s.resolution           = 4096;
            s.directionalCascades  = 4;
            s.directionalStableFit = true;
            s.pointLightEnabled    = true;
            s.maxPointLightShadows = MAX_POINT_LIGHTS;
            break;
        }
        s.resetDirectionalCascadeSplitRatios();
        return s;
    }
};

namespace shadow_parse
{

inline std::string toLowerCopy(std::string_view text)
{
    std::string normalized(text);
    std::transform(normalized.begin(), normalized.end(), normalized.begin(), [](unsigned char ch)
                   { return static_cast<char>(std::tolower(ch)); });
    return normalized;
}

/// Parse a shadow-quality token ("off"/"low"/"medium"/"high"/"ultra").
inline bool tryParseShadowQualityValue(std::string_view text, EShadowQuality::T& outQuality)
{
    const std::string normalized = toLowerCopy(text);
    if (normalized == "off") {
        outQuality = EShadowQuality::Off;
        return true;
    }
    if (normalized == "low") {
        outQuality = EShadowQuality::Low;
        return true;
    }
    if (normalized == "medium") {
        outQuality = EShadowQuality::Medium;
        return true;
    }
    if (normalized == "high") {
        outQuality = EShadowQuality::High;
        return true;
    }
    if (normalized == "ultra") {
        outQuality = EShadowQuality::Ultra;
        return true;
    }
    return false;
}

/// Parse a shadow-filter token ("hard"/"pcf_low"/"pcf_high").
inline bool tryParseShadowFilterValue(std::string_view text, EShadowFilter::T& outFilter)
{
    const std::string normalized = toLowerCopy(text);
    if (normalized == "hard") {
        outFilter = EShadowFilter::Hard;
        return true;
    }
    if (normalized == "pcf_low" || normalized == "pcflow" || normalized == "pcf-low") {
        outFilter = EShadowFilter::PCF_Low;
        return true;
    }
    if (normalized == "pcf_high" || normalized == "pcfhigh" || normalized == "pcf-high") {
        outFilter = EShadowFilter::PCF_High;
        return true;
    }
    return false;
}

} // namespace shadow_parse

} // namespace ya

// Registered so a configuration document can name a preset or give its value.
YA_REFLECT_ENUM_BEGIN(ya::EShadowQuality::T)
YA_REFLECT_ENUM_VALUE(Off)
YA_REFLECT_ENUM_VALUE(Low)
YA_REFLECT_ENUM_VALUE(Medium)
YA_REFLECT_ENUM_VALUE(High)
YA_REFLECT_ENUM_VALUE(Ultra)
YA_REFLECT_ENUM_END()

YA_REFLECT_ENUM_BEGIN(ya::EShadowFilter::T)
YA_REFLECT_ENUM_VALUE(Hard)
YA_REFLECT_ENUM_VALUE(PCF_Low)
YA_REFLECT_ENUM_VALUE(PCF_High)
YA_REFLECT_ENUM_END()
