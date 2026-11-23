#pragma once

#include "Core/Reflection/Reflection.h"
#include "Render3D/Common/ShadowSettings.h"
#include "Render3D/Common/PostProcessingState.h"

#include <array>
#include <optional>

namespace ya
{

/// Automation shadow overrides applied on top of ShadowSettings. Lives with
/// the shared render contract so framework modules can consume it without
/// reaching the Host.
struct AppAutomationShadowOverrides
{
    YA_REFLECT_BEGIN_NAMED(AppAutomationShadowOverrides, "AppAutomationShadowOverrides")
    YA_REFLECT_FIELD(quality)
    YA_REFLECT_FIELD(resolution)
    YA_REFLECT_FIELD(directionalEnabled)
    YA_REFLECT_FIELD(pointLightEnabled)
    YA_REFLECT_FIELD(pointLightUseIndirect)
    YA_REFLECT_FIELD(pointLightIndirectCullEnabled)
    YA_REFLECT_FIELD(maxPointLightShadows)
    YA_REFLECT_FIELD(filter)
    YA_REFLECT_FIELD(bias)
    YA_REFLECT_FIELD(normalBias)
    YA_REFLECT_FIELD(directionalDistance)
    YA_REFLECT_FIELD(directionalCascades)
    YA_REFLECT_FIELD(directionalCascadeSplitRatios)
    YA_REFLECT_FIELD(directionalDepthRangeMultiplier)
    YA_REFLECT_END()

    std::optional<EShadowQuality::T> quality;
    std::optional<uint32_t>          resolution;
    std::optional<bool>              directionalEnabled;
    std::optional<bool>              pointLightEnabled;
    std::optional<bool>              pointLightUseIndirect;
    std::optional<bool>              pointLightIndirectCullEnabled;
    std::optional<uint32_t>          maxPointLightShadows;
    std::optional<EShadowFilter::T>  filter;
    std::optional<float>             bias;
    std::optional<float>             normalBias;
    std::optional<float>             directionalDistance;
    std::optional<uint32_t>          directionalCascades;
    std::optional<std::array<float, MAX_DIRECTIONAL_CASCADES - 1>> directionalCascadeSplitRatios;
    std::optional<float>             directionalDepthRangeMultiplier;
};

} // namespace ya
