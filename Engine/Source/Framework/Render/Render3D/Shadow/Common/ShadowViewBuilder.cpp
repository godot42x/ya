#include "Render3D/Shadow/Common/ShadowViewBuilder.h"
#include "Render3D/Shadow/Common/ShadowMapResources.h"

#include <format>

namespace ya::ShadowViewBuilder
{

LayerViews buildLayerViews(IRenderResourceFactory* resourceFactory,
                           const std::shared_ptr<IImage>& directionalImage,
                           const std::shared_ptr<IImage>& pointImage,
                           std::string_view               labelPrefix)
{
    YA_CORE_ASSERT(resourceFactory, "Shadow view builder requires a resource factory");
    YA_CORE_ASSERT(directionalImage && pointImage, "Shadow view builder requires both shadow images");

    LayerViews views{};
    const std::string prefix(labelPrefix);

    views.directionalDepthIV = resourceFactory->createImageView(
        directionalImage,
        ImageViewCreateInfo{
            .label          = std::format("{} Directional Depth IV", prefix),
            .viewType       = EImageViewType::View2DArray,
            .aspectFlags    = EImageAspect::Depth,
            .baseMipLevel   = 0,
            .levelCount     = 1,
            .baseArrayLayer = 0,
            .layerCount     = MAX_DIRECTIONAL_CASCADES,
        });

    views.pointCubeArrayIV = resourceFactory->createImageView(
        pointImage,
        ImageViewCreateInfo{
            .label          = std::format("{} Point CubeArray IV", prefix),
            .viewType       = EImageViewType::ViewCubeArray,
            .aspectFlags    = EImageAspect::Depth,
            .baseMipLevel   = 0,
            .levelCount     = 1,
            .baseArrayLayer = 0,
            .layerCount     = MAX_POINT_LIGHTS * SHADOW_POINT_LIGHT_LAYER_STRIDE,
        });

    for (uint32_t lightIndex = 0; lightIndex < MAX_POINT_LIGHTS; ++lightIndex) {
        for (uint32_t faceIndex = 0; faceIndex < 6; ++faceIndex) {
            views.pointFaceIVs[lightIndex][faceIndex] = resourceFactory->createImageView(
                pointImage,
                ImageViewCreateInfo{
                    .label          = std::format("{} Point[{}] Face[{}]", prefix, lightIndex, faceIndex),
                    .viewType       = EImageViewType::View2D,
                    .aspectFlags    = EImageAspect::Depth,
                    .baseMipLevel   = 0,
                    .levelCount     = 1,
                    .baseArrayLayer = getPointShadowFaceLayer(lightIndex, faceIndex),
                    .layerCount     = 1,
                });
        }
    }

    return views;
}

} // namespace ya::ShadowViewBuilder
