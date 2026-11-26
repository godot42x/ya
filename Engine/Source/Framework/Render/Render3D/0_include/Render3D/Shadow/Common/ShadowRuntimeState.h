#pragma once

#include "Render3D/Common/ShadowSettings.h"

#include <array>

namespace ya
{

struct IImageView;
struct Sampler;

struct ShadowRuntimeState
{
    bool     bEnableShadowMapping    = true;
    bool     bEnablePointLightShadow = true;
    uint32_t maxShadowedPointLights  = 1;
    uint32_t shadowMapResolution     = 1024;
    EShadowFilter::T filter          = EShadowFilter::Hard;
    float            bias            = 0.0005f;
    float            normalBiasTexels      = 0.02f;
    /// Directional cascade bias, in texels of each cascade depth window.
    float            directionalBiasTexels = 2.0f;

    IImageView* directionalDepthIV = nullptr;
    /// One cube array over every shadowed light's faces; every path binds this
    /// single descriptor and picks the cube with the sample coordinate's w.
    IImageView* pointCubeArrayIV = nullptr;
    IImageView* spotDepthIV      = nullptr;
    float       spotShadowTexelSize = 0.0f;
    Sampler*                                  sampler = nullptr;

    [[nodiscard]] bool hasShadowResources() const
    {
        return directionalDepthIV && sampler;
    }
};

} // namespace ya
