#include "Render3D/Shadow/Common/ShadowViewBuilder.h"
#include "Render3D/Shadow/Common/ShadowMapResources.h"

#include <format>

namespace ya::ShadowViewBuilder
{

LayerViews buildLayerViews(IRenderResourceFactory* resourceFactory,
                           ImageResource&          directional,
                           ImageResource&          point,
                           ImageResource&          spot,
                           std::string_view        labelPrefix)
{
    YA_CORE_ASSERT(resourceFactory, "Shadow view builder requires a resource factory");
    YA_CORE_ASSERT(directional.image && point.image && spot.image, "Shadow view builder requires all shadow images");

    // A rebuild replaces the previous layer views of the same images.
    directional.retainedResources.clear();
    point.retainedResources.clear();
    spot.retainedResources.clear();

    const auto retain = [](ImageResource& resource, stdptr<IImageView> view)
    {
        if (view) {
            resource.retainedResources.emplace_back(view);
        }
        return view;
    };

    LayerViews        views{};
    const std::string prefix(labelPrefix);

    // One 2D view per cascade: the panel (and anything else that wants a single
    // cascade rather than the whole array) needs to address a layer separately.
    for (uint32_t cascadeIndex = 0; cascadeIndex < MAX_DIRECTIONAL_CASCADES; ++cascadeIndex) {
        views.directionalCascadeIVs[cascadeIndex] = retain(
            directional, resourceFactory->createImageView(
                             directional.image,
                             ImageViewCreateInfo{
                                 .label          = std::format("{} Directional Cascade {} IV", prefix, cascadeIndex),
                                 .viewType       = EImageViewType::View2D,
                                 .aspectFlags    = EImageAspect::Depth,
                                 .baseMipLevel   = 0,
                                 .levelCount     = 1,
                                 .baseArrayLayer = cascadeIndex,
                                 .layerCount     = 1,
                             }));
    }

    for (uint32_t lightIndex = 0; lightIndex < MAX_POINT_LIGHTS; ++lightIndex) {
        for (uint32_t faceIndex = 0; faceIndex < 6; ++faceIndex) {
            views.pointFaceIVs[lightIndex][faceIndex] = retain(
                point, resourceFactory->createImageView(
                           point.image,
                           ImageViewCreateInfo{
                               .label          = std::format("{} Point[{}] Face[{}]", prefix, lightIndex, faceIndex),
                               .viewType       = EImageViewType::View2D,
                               .aspectFlags    = EImageAspect::Depth,
                               .baseMipLevel   = 0,
                               .levelCount     = 1,
                               .baseArrayLayer = getPointShadowFaceLayer(lightIndex, faceIndex),
                               .layerCount     = 1,
                           }));
        }
    }

    for (uint32_t slot = 0; slot < MAX_SPOT_LIGHT_SHADOWS; ++slot) {
        views.spotLayerIVs[slot] = retain(
            spot, resourceFactory->createImageView(
                      spot.image,
                      ImageViewCreateInfo{
                          .label          = std::format("{} Spot[{}]", prefix, slot),
                          .viewType       = EImageViewType::View2D,
                          .aspectFlags    = EImageAspect::Depth,
                          .baseMipLevel   = 0,
                          .levelCount     = 1,
                          .baseArrayLayer = slot,
                          .layerCount     = 1,
                      }));
    }

    return views;
}

} // namespace ya::ShadowViewBuilder
