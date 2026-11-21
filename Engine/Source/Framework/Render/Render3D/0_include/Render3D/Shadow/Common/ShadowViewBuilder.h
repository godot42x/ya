#pragma once

#include "RHI/Core/RenderResourceFactory.h"

#include <array>
#include <memory>
#include <string_view>

namespace ya::ShadowViewBuilder
{

struct LayerViews
{
    stdptr<IImageView>                                              directionalDepthIV;
    stdptr<IImageView>                                              pointCubeArrayIV;
    std::array<std::array<stdptr<IImageView>, 6>, MAX_POINT_LIGHTS> pointFaceIVs{};
};

[[nodiscard]] LayerViews buildLayerViews(IRenderResourceFactory* resourceFactory,
                                         const std::shared_ptr<IImage>& directionalImage,
                                         const std::shared_ptr<IImage>& pointImage,
                                         std::string_view               labelPrefix);

} // namespace ya::ShadowViewBuilder
