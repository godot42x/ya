#pragma once

#include "RHI/Core/RenderResourceFactory.h"

#include <array>
#include <memory>
#include <string_view>

namespace ya
{

struct ImageResource;

namespace ShadowViewBuilder
{

struct LayerViews
{
    std::array<stdptr<IImageView>, MAX_DIRECTIONAL_CASCADES>         directionalCascadeIVs{};
    std::array<stdptr<IImageView>, MAX_SPOT_LIGHT_SHADOWS>           spotLayerIVs{};
    std::array<std::array<stdptr<IImageView>, 6>, MAX_POINT_LIGHTS>  pointFaceIVs{};
};

/// Builds the per-layer views of the three shadow arrays and registers each one
/// on the resource that owns it (ImageResource::retainedResources), replacing the
/// previous layer views. The whole-array views are the resources' default views.
[[nodiscard]] LayerViews buildLayerViews(IRenderResourceFactory* resourceFactory,
                                         ImageResource&          directional,
                                         ImageResource&          point,
                                         ImageResource&          spot,
                                         std::string_view        labelPrefix);

} // namespace ShadowViewBuilder
} // namespace ya
