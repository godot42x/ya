#include "Render3D/Shadow/Common/ShadowMapResources.h"

#include "Render3D/Shadow/Common/ShadowViewBuilder.h"

namespace ya
{

void ShadowMapResources::init(IRender* render, const ShadowMapResourceDesc& desc)
{
    YA_CORE_ASSERT(render, "ShadowMapResources requires render device");

    directionalExtent = desc.directionalExtent;
    pointExtent       = desc.pointExtent;
    depthFormat       = desc.depthFormat;

    auto* resourceFactory = render->getResourceFactory();
    const auto makeImage  = [&](std::string_view label, Extent2D extent, uint32_t layers, EImageCreateFlag::T flags)
    {
        return resourceFactory->createImage(ImageCreateInfo{
            .label         = std::string(label),
            .format        = desc.depthFormat,
            .extent        = {.width = extent.width, .height = extent.height, .depth = 1},
            .mipLevels     = 1,
            .arrayLayers   = layers,
            .samples       = ESampleCount::Sample_1,
            .usage         = EImageUsage::DepthStencilAttachment | EImageUsage::Sampled,
            .initialLayout = EImageLayout::Undefined,
            .flags         = flags,
        });
    };

    directionalImage = makeImage(std::format("{} Directional", desc.imageLabel), directionalExtent,
                                 MAX_DIRECTIONAL_CASCADES, EImageCreateFlag::None);
    YA_CORE_ASSERT(directionalImage, "Failed to create directional shadow image");

    pointImage = makeImage(std::format("{} Point", desc.imageLabel), pointExtent,
                           MAX_POINT_LIGHTS * SHADOW_POINT_LIGHT_LAYER_STRIDE, EImageCreateFlag::CubeCompatible);
    YA_CORE_ASSERT(pointImage, "Failed to create point shadow image");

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
    directionalDepthIV.reset();
    pointCubeArrayIV.reset();
    for (auto& faceViews : pointFaceIVs) {
        for (auto& imageView : faceViews) {
            imageView.reset();
        }
    }
    directionalImage.reset();
    pointImage.reset();
    sampler.reset();
    directionalExtent = {};
    pointExtent       = {};
    depthFormat       = EFormat::Undefined;
}

void ShadowMapResources::rebuildViews(IRender* render, std::string_view viewLabelPrefix)
{
    YA_CORE_ASSERT(render, "ShadowMapResources requires render device");
    YA_CORE_ASSERT(directionalImage && pointImage, "ShadowMapResources requires both shadow images");

    directionalDepthIV.reset();
    pointCubeArrayIV.reset();
    for (auto& faceViews : pointFaceIVs) {
        for (auto& imageView : faceViews) {
            imageView.reset();
        }
    }

    auto* resourceFactory = render->getResourceFactory();
    auto  views           = ShadowViewBuilder::buildLayerViews(resourceFactory, directionalImage, pointImage, viewLabelPrefix);
    directionalDepthIV    = std::move(views.directionalDepthIV);
    pointCubeArrayIV      = std::move(views.pointCubeArrayIV);
    pointFaceIVs          = std::move(views.pointFaceIVs);
}

} // namespace ya
