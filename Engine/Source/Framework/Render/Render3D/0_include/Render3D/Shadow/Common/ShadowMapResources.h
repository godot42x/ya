#pragma once

#include "RHI/Core/Image.h"
#include "RHI/Render.h"
#include "RHI/Core/Sampler.h"
#include "RHI/Render.h"

#include <array>
#include <string_view>

namespace ya
{

constexpr uint32_t SHADOW_DIRECTIONAL_LAYER_INDEX      = 0;
constexpr uint32_t SHADOW_RESERVED_DIRECTIONAL_LAYERS  = 6;
constexpr uint32_t SHADOW_POINT_LIGHT_LAYER_STRIDE     = 6;
constexpr uint32_t SHADOW_POINT_LIGHT_BASE_LAYER_INDEX = SHADOW_RESERVED_DIRECTIONAL_LAYERS;

/// A spot is one perspective projection, so it takes one 2D slice instead of a
/// cube. Its slots follow the point-light faces so a cascade layer can never be
/// aliased by a spot slice.
constexpr uint32_t MAX_SPOT_LIGHT_SHADOWS = 4;

constexpr uint32_t getShadowPointLightBaseLayer(uint32_t lightIndex)
{
    return SHADOW_POINT_LIGHT_BASE_LAYER_INDEX + lightIndex * SHADOW_POINT_LIGHT_LAYER_STRIDE;
}

constexpr uint32_t SHADOW_SPOT_BASE_LAYER_INDEX =
    SHADOW_POINT_LIGHT_BASE_LAYER_INDEX + MAX_POINT_LIGHTS * SHADOW_POINT_LIGHT_LAYER_STRIDE;

constexpr uint32_t getShadowSpotLayer(uint32_t spotSlot)
{
    return SHADOW_SPOT_BASE_LAYER_INDEX + spotSlot;
}

constexpr uint32_t getShadowTotalLayerCount()
{
    return SHADOW_SPOT_BASE_LAYER_INDEX + MAX_SPOT_LIGHT_SHADOWS;
}

struct ShadowMapResourceDesc
{
    std::string_view imageLabel;
    std::string_view samplerLabel;
    std::string_view viewLabelPrefix;
    Extent2D         extent{};
    EFormat::T       depthFormat = EFormat::D32_SFLOAT;
};

struct ShadowMapResources
{
    stdptr<Sampler>                                                 sampler;
    stdptr<IImage>                                                  depthImage;
    Extent2D                                                        extent{};
    EFormat::T                                                      depthFormat = EFormat::Undefined;
    uint32_t                                                        layerCount = 0;
    stdptr<IImageView>                                              directionalDepthIV;
    /// One cube-array view over every point-light face: the light pass binds a
    /// single descriptor and picks the cube with the sample coordinate's w.
    stdptr<IImageView>                                              pointCubeArrayIV;
    std::array<stdptr<IImageView>, MAX_POINT_LIGHTS>                pointCubeIVs{};
    std::array<std::array<stdptr<IImageView>, 6>, MAX_POINT_LIGHTS> pointFaceIVs{};

    void init(IRender* render, const ShadowMapResourceDesc& desc);
    void destroy();
    void rebuildViews(IRender* render, std::string_view viewLabelPrefix);
};

} // namespace ya
