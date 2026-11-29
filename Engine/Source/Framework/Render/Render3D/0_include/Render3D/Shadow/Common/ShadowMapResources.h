#pragma once

#include "RHI/Core/Image.h"
#include "RHI/Core/ImageResource.h"
#include "RHI/Render.h"
#include "RHI/Core/Sampler.h"

#include <array>
#include <string_view>

namespace ya
{

constexpr uint32_t SHADOW_POINT_LIGHT_LAYER_STRIDE = 6;

/// Point shadows live in their own cube array at their own resolution: six faces
/// per light make a cascade-sized texel wasteful, and the two classes disagree
/// about what one texel covers.
constexpr uint32_t SHADOW_POINT_RESOLUTION = 512;

constexpr uint32_t getPointShadowFaceLayer(uint32_t lightIndex, uint32_t faceIndex)
{
    return lightIndex * SHADOW_POINT_LIGHT_LAYER_STRIDE + faceIndex;
}

struct ShadowMapResourceDesc
{
    std::string_view imageLabel;
    std::string_view samplerLabel;
    std::string_view viewLabelPrefix;
    Extent2D         directionalExtent{};
    Extent2D         pointExtent{};
    Extent2D         spotExtent{};
    EFormat::T       depthFormat = EFormat::D32_SFLOAT;
};

/// Directional cascades and point cubes are separate images: they disagree on
/// resolution and on layer budget, and one atlas forced both on each other.
///
/// Each array is one ImageResource: its default view is the whole array (what the
/// pipelines bind) and the per-layer views are retained by that resource, so one
/// image has one owner for both its storage and its views.
struct ShadowMapResources
{
    stdptr<Sampler>       sampler;
    stdptr<ImageResource> directionalResource;
    stdptr<ImageResource> pointResource;
    stdptr<ImageResource> spotResource;
    Extent2D              directionalExtent{};
    Extent2D              pointExtent{};
    Extent2D              spotExtent{};
    EFormat::T            depthFormat = EFormat::Undefined;
    std::array<stdptr<IImageView>, MAX_DIRECTIONAL_CASCADES>        directionalCascadeIVs{};
    std::array<stdptr<IImageView>, MAX_SPOT_LIGHT_SHADOWS>          spotLayerIVs{};
    std::array<std::array<stdptr<IImageView>, 6>, MAX_POINT_LIGHTS> pointFaceIVs{};

    void init(IRender* render, const ShadowMapResourceDesc& desc);
    void destroy();
    void rebuildViews(IRender* render, std::string_view viewLabelPrefix);

    [[nodiscard]] bool isValid() const
    {
        return directionalResource && directionalResource->isValid() && pointResource && pointResource->isValid()
            && spotResource && spotResource->isValid();
    }
};

} // namespace ya
