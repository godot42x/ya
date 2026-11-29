#include "RHI/Core/RenderTexture.h"

namespace ya
{

std::shared_ptr<RenderTexture> RenderTexture::create(
    IRenderResourceFactory& factory,
    const RenderTextureCreateInfo& ci)
{
    auto resource = createImageResource(factory, ci);
    if (!resource) {
        return nullptr;
    }

    auto texture      = std::make_shared<RenderTexture>();
    texture->resource = std::move(resource);
    return texture;
}

std::shared_ptr<RenderTexture> RenderTexture::wrap(
    std::shared_ptr<IImage> image,
    std::shared_ptr<IImageView> view,
    const std::string& label)
{
    auto resource = wrapImageResource(std::move(image), std::move(view), label);
    if (!resource) {
        return nullptr;
    }

    return adopt(std::move(resource));
}

std::shared_ptr<RenderTexture> RenderTexture::adopt(
    std::shared_ptr<ImageResource> imageResource,
    const std::string& label)
{
    auto resource = adoptImageResource(std::move(imageResource), label);
    if (!resource) {
        return nullptr;
    }

    auto texture      = std::make_shared<RenderTexture>();
    texture->resource = std::move(resource);
    return texture;
}

} // namespace ya
