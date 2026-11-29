#include "RHI/Core/Texture.h"

#include "RHI/Core/BuiltinTextureSource.h"

#include <format>

namespace ya
{

std::shared_ptr<Texture> Texture::from(std::shared_ptr<ImageResource> resource,
                                       const std::string&             label,
                                       ESamplerCategory               samplerCategory)
{
    if (!resource) {
        return nullptr;
    }

    auto texture              = ya::make_shared<Texture>();
    texture->resource         = std::move(resource);
    texture->_label           = label.empty() ? texture->resource->label : label;
    texture->_samplerCategory = samplerCategory;
    return texture;
}

void Texture::setLabel(const std::string& label)
{
    _label = label;
    if (!resource) {
        return;
    }
    if (resource->image) {
        resource->image->setDebugName(std::format("Texture_Image_{}", label));
    }
    if (resource->defaultView) {
        resource->defaultView->setDebugName(std::format("Texture_ImageView_{}", label));
    }
}

ImageViewHandle TextureBinding::getImageViewHandle() const
{
    if (texture && texture->getImageView()) {
        return texture->getImageView()->getHandle();
    }
    if (auto* source = getBuiltinTextureSource()) {
        if (auto white = source->getWhiteTexture(); white && white->getImageView()) {
            return white->getImageView()->getHandle();
        }
    }
    return ImageViewHandle{};
}

SamplerHandle TextureBinding::getSamplerHandle() const
{
    if (sampler) {
        return sampler->getHandle();
    }
    if (auto* source = getBuiltinTextureSource()) {
        if (auto defaultSampler = source->getDefaultSampler()) {
            return defaultSampler->getHandle();
        }
    }
    return SamplerHandle{};
}

} // namespace ya
