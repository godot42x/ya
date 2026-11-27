#include "Render3D/Shadow/Common/ShadowViewBuilder.h"
#include "Render3D/Shadow/Common/ShadowMapResources.h"

#include <format>

namespace ya::ShadowViewBuilder
{

LayerViews buildLayerViews(IRenderResourceFactory* resourceFactory,
                           const std::shared_ptr<IImage>& directionalImage,
                           const std::shared_ptr<IImage>& pointImage,
                           const std::shared_ptr<IImage>& spotImage,
                           std::string_view               labelPrefix)
{
    YA_CORE_ASSERT(resourceFactory, "Shadow view builder requires a resource factory");
    YA_CORE_ASSERT(directionalImage && pointImage && spotImage, "Shadow view builder requires all shadow images");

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

    // One 2D view per cascade: the panel (and anything else that wants a single
    // cascade rather than the whole array) needs to address a layer separately.
    for (uint32_t cascadeIndex = 0; cascadeIndex < MAX_DIRECTIONAL_CASCADES; ++cascadeIndex) {
        views.directionalCascadeIVs[cascadeIndex] = resourceFactory->createImageView(
            directionalImage,
            ImageViewCreateInfo{
                .label          = std::format("{} Directional Cascade {} IV", prefix, cascadeIndex),
                .viewType       = EImageViewType::View2D,
                .aspectFlags    = EImageAspect::Depth,
                .baseMipLevel   = 0,
                .levelCount     = 1,
                .baseArrayLayer = cascadeIndex,
                .layerCount     = 1,
            });
    }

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

    views.spotDepthIV = resourceFactory->createImageView(
        spotImage,
        ImageViewCreateInfo{
            .label          = std::format("{} Spot Depth IV", prefix),
            .viewType       = EImageViewType::View2DArray,
            .aspectFlags    = EImageAspect::Depth,
            .baseMipLevel   = 0,
            .levelCount     = 1,
            .baseArrayLayer = 0,
            .layerCount     = MAX_SPOT_LIGHT_SHADOWS,
        });

    for (uint32_t slot = 0; slot < MAX_SPOT_LIGHT_SHADOWS; ++slot) {
        views.spotLayerIVs[slot] = resourceFactory->createImageView(
            spotImage,
            ImageViewCreateInfo{
                .label          = std::format("{} Spot[{}]", prefix, slot),
                .viewType       = EImageViewType::View2D,
                .aspectFlags    = EImageAspect::Depth,
                .baseMipLevel   = 0,
                .levelCount     = 1,
                .baseArrayLayer = slot,
                .layerCount     = 1,
            });
    }

    return views;
}

} // namespace ya::ShadowViewBuilder
