#include "RHI/Core/ImageResource.h"

namespace ya
{

namespace
{

EImageAspect::T resolveAspectFlags(const ImageResourceCreateInfo& ci)
{
    return ci.isDepth ? EImageAspect::Depth : EImageAspect::Color;
}

EImageViewType::T resolveViewType(const ImageResourceCreateInfo& ci)
{
    if (ci.layerCount == 6 && !ci.isDepth) {
        return EImageViewType::ViewCube;
    }

    if (ci.layerCount > 1) {
        return EImageViewType::View2DArray;
    }

    return EImageViewType::View2D;
}

ImageResourceDesc makeImageResourceDesc(const ImageResourceCreateInfo& ci)
{
    return ImageResourceDesc{
        .image = ImageCreateInfo{
            .label       = ci.label,
            .format      = ci.format,
            .extent      = {
                .width  = ci.width,
                .height = ci.height,
                .depth  = 1,
            },
            .mipLevels   = ci.mipLevels,
            .arrayLayers = ci.layerCount,
            .samples     = ci.samples,
            .usage       = ci.usage,
            .initialLayout = EImageLayout::Undefined,
            .flags       = (ci.layerCount == 6 && !ci.isDepth)
                               ? EImageCreateFlag::CubeCompatible
                               : EImageCreateFlag::None,
        },
        .defaultView = ImageViewCreateInfo{
            .label          = ci.label.empty() ? std::string{} : ci.label + ".defaultView",
            .viewType       = resolveViewType(ci),
            .aspectFlags    = resolveAspectFlags(ci),
            .baseMipLevel   = 0,
            .levelCount     = ci.mipLevels,
            .baseArrayLayer = 0,
            .layerCount     = ci.layerCount,
        },
    };
}

} // namespace

std::shared_ptr<ImageResource> createImageResource(
    IRenderResourceFactory& factory,
    const ImageResourceDesc& desc)
{
    auto image = factory.createImage(desc.image);
    if (!image) {
        YA_CORE_ERROR("Failed to create image resource '{}'", desc.image.label);
        return nullptr;
    }

    auto view = factory.createImageView(image, desc.defaultView);
    if (!view) {
        YA_CORE_ERROR("Failed to create default view for image resource '{}'", desc.image.label);
        return nullptr;
    }

    auto resource         = std::make_shared<ImageResource>();
    resource->label       = desc.image.label;
    resource->desc        = desc;
    resource->image       = std::move(image);
    resource->defaultView = std::move(view);
    return resource;
}

std::shared_ptr<ImageResource> createImageResource(
    IRenderResourceFactory& factory,
    const ImageResourceCreateInfo& ci)
{
    YA_CORE_ASSERT(ci.width > 0, "createImageResource requires width > 0");
    YA_CORE_ASSERT(ci.height > 0, "createImageResource requires height > 0");
    YA_CORE_ASSERT(ci.layerCount > 0, "createImageResource requires layerCount > 0");
    YA_CORE_ASSERT(ci.mipLevels > 0, "createImageResource requires mipLevels > 0");

    return createImageResource(factory, makeImageResourceDesc(ci));
}

std::shared_ptr<ImageResource> wrapImageResource(
    std::shared_ptr<IImage> image,
    std::shared_ptr<IImageView> view,
    const std::string& label)
{
    if (!image || !view) {
        YA_CORE_ERROR("Failed to wrap image resource '{}': missing image or image view", label);
        return nullptr;
    }

    auto resource         = std::make_shared<ImageResource>();
    resource->label       = label;
    resource->image       = std::move(image);
    resource->defaultView = std::move(view);
    resource->retainedResources.push_back(resource->image);
    resource->retainedResources.push_back(resource->defaultView);
    return resource;
}

std::shared_ptr<ImageResource> adoptImageResource(
    std::shared_ptr<ImageResource> resource,
    const std::string& label)
{
    if (!resource) {
        YA_CORE_ERROR("Failed to adopt image resource: resource is null");
        return nullptr;
    }

    if (!label.empty() && resource->label.empty()) {
        resource->label = label;
    }

    return resource;
}

} // namespace ya
