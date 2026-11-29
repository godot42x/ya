#include "Render3D/Shadow/Common/ShadowMapResources.h"

#include "Render3D/Shadow/Common/ShadowViewBuilder.h"

#include <format>

namespace ya
{

void ShadowMapResources::init(IRender* render, const ShadowMapResourceDesc& desc)
{
    YA_CORE_ASSERT(render, "ShadowMapResources requires render device");

    directionalExtent = desc.directionalExtent;
    pointExtent       = desc.pointExtent;
    spotExtent        = desc.spotExtent;
    depthFormat       = desc.depthFormat;

    auto* resourceFactory = render->getResourceFactory();
    const auto makeResource = [&](std::string         imageLabel,
                                  Extent2D            extent,
                                  uint32_t            layers,
                                  EImageCreateFlag::T flags,
                                  EImageViewType::T   viewType,
                                  std::string         viewLabel)
    {
        return createImageResource(
            *resourceFactory,
            ImageResourceDesc{
                .image       = ImageCreateInfo{
                    .label         = std::move(imageLabel),
                    .format        = desc.depthFormat,
                    .extent        = {.width = extent.width, .height = extent.height, .depth = 1},
                    .mipLevels     = 1,
                    .arrayLayers   = layers,
                    .samples       = ESampleCount::Sample_1,
                    .usage         = EImageUsage::DepthStencilAttachment | EImageUsage::Sampled,
                    .initialLayout = EImageLayout::Undefined,
                    .flags         = flags,
                },
                .defaultView = ImageViewCreateInfo{
                    .label          = std::move(viewLabel),
                    .viewType       = viewType,
                    .aspectFlags    = EImageAspect::Depth,
                    .baseMipLevel   = 0,
                    .levelCount     = 1,
                    .baseArrayLayer = 0,
                    .layerCount     = layers,
                },
            });
    };

    directionalResource = makeResource(std::format("{} Directional", desc.imageLabel), directionalExtent,
                                       MAX_DIRECTIONAL_CASCADES, EImageCreateFlag::None, EImageViewType::View2DArray,
                                       std::format("{} Directional Depth IV", desc.viewLabelPrefix));
    YA_CORE_ASSERT(directionalResource, "Failed to create directional shadow image");

    pointResource = makeResource(std::format("{} Point", desc.imageLabel), pointExtent,
                                 MAX_POINT_LIGHTS * SHADOW_POINT_LIGHT_LAYER_STRIDE, EImageCreateFlag::CubeCompatible,
                                 EImageViewType::ViewCubeArray,
                                 std::format("{} Point CubeArray IV", desc.viewLabelPrefix));
    YA_CORE_ASSERT(pointResource, "Failed to create point shadow image");

    spotResource = makeResource(std::format("{} Spot", desc.imageLabel), spotExtent, MAX_SPOT_LIGHT_SHADOWS,
                                EImageCreateFlag::None, EImageViewType::View2DArray,
                                std::format("{} Spot Depth IV", desc.viewLabelPrefix));
    YA_CORE_ASSERT(spotResource, "Failed to create spot shadow image");

    sampler = resourceFactory->createSampler(SamplerDesc{
        .label        = std::string(desc.samplerLabel),
        .minFilter    = EFilter::Linear,
        .magFilter    = EFilter::Linear,
        .mipmapMode   = ESamplerMipmapMode::Linear,
        .addressModeU = ESamplerAddressMode::ClampToBorder,
        .addressModeV = ESamplerAddressMode::ClampToBorder,
        .addressModeW = ESamplerAddressMode::ClampToBorder,
        .borderColor  = SamplerDesc::BorderColor{.type = SamplerDesc::EBorderColor::FloatOpaqueWhite, .color = {1, 1, 1, 1}},
    });

    rebuildViews(render, desc.viewLabelPrefix);
}

void ShadowMapResources::destroy()
{
    for (auto& cascadeView : directionalCascadeIVs) {
        cascadeView.reset();
    }
    for (auto& layerView : spotLayerIVs) {
        layerView.reset();
    }
    for (auto& faceViews : pointFaceIVs) {
        for (auto& imageView : faceViews) {
            imageView.reset();
        }
    }
    directionalResource.reset();
    pointResource.reset();
    spotResource.reset();
    sampler.reset();
    directionalExtent = {};
    pointExtent       = {};
    spotExtent        = {};
    depthFormat       = EFormat::Undefined;
}

void ShadowMapResources::rebuildViews(IRender* render, std::string_view viewLabelPrefix)
{
    YA_CORE_ASSERT(render, "ShadowMapResources requires render device");
    YA_CORE_ASSERT(directionalResource && pointResource && spotResource, "ShadowMapResources requires all shadow images");

    for (auto& cascadeView : directionalCascadeIVs) {
        cascadeView.reset();
    }
    for (auto& layerView : spotLayerIVs) {
        layerView.reset();
    }
    for (auto& faceViews : pointFaceIVs) {
        for (auto& imageView : faceViews) {
            imageView.reset();
        }
    }

    auto* resourceFactory = render->getResourceFactory();
    auto  views = ShadowViewBuilder::buildLayerViews(resourceFactory, *directionalResource, *pointResource,
                                                     *spotResource, viewLabelPrefix);
    directionalCascadeIVs = std::move(views.directionalCascadeIVs);
    spotLayerIVs          = std::move(views.spotLayerIVs);
    pointFaceIVs          = std::move(views.pointFaceIVs);
}

} // namespace ya
