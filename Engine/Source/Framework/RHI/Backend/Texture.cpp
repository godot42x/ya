#include "RHI/Core/Texture.h"

#include "RHI/Core/BuiltinTextureSource.h"
#include "stb/stb_image.h"

#include <cstring>
#include <format>

namespace ya
{

namespace
{
struct OwnedCubeMapFace
{
    uint32_t             width    = 0;
    uint32_t             height   = 0;
    uint32_t             channels = 4;
    EFormat::T           format   = EFormat::R8G8B8A8_UNORM;
    std::vector<uint8_t> bytes;

    [[nodiscard]] bool isValid() const
    {
        return !bytes.empty() && width > 0 && height > 0;
    }
};

std::shared_ptr<Texture> makeTexture(std::shared_ptr<ImageResource> resource,
                                     const std::string&             label,
                                     uint32_t                       channels)
{
    auto texture = Texture::from(std::move(resource), label);
    if (texture) {
        texture->_channels = channels;
    }
    return texture;
}
} // namespace

std::shared_ptr<Texture> Texture::from(std::shared_ptr<ImageResource> resource,
                                       const std::string&             label,
                                       ESamplerCategory               samplerCategory)
{
    if (!resource) {
        return nullptr;
    }

    auto texture              = createShared();
    texture->resource         = std::move(resource);
    texture->_label           = label.empty() ? texture->resource->label : label;
    texture->_width           = texture->resource->getWidth();
    texture->_height          = texture->resource->getHeight();
    texture->_format          = texture->resource->getFormat();
    texture->_mipLevels       = texture->resource->desc.defaultView.levelCount;
    texture->_samplerCategory = samplerCategory;
    return texture;
}

std::shared_ptr<Texture> Texture::fromMemory(IRender& render, const TextureMemoryCreateInfo& ci)
{
    if (!ci.memory.isValid()) {
        YA_CORE_ERROR("Texture::fromMemory: invalid texture memory for '{}'", ci.filepath);
        return nullptr;
    }

    const std::string label = ci.label.empty() ? ci.filepath : ci.label;
    auto texture = makeTexture(createUploadedImageResource(render, ci.memory, label), label, ci.memory.channels);
    if (!texture) {
        return nullptr;
    }
    texture->_filepath = ci.filepath;

    YA_CORE_TRACE("Created texture from memory: {} ({}x{})", label, ci.memory.width, ci.memory.height);
    return texture;
}

std::shared_ptr<Texture> Texture::fromData(IRender&                               render,
                                           uint32_t                               width,
                                           uint32_t                               height,
                                           const std::vector<ColorRGBA<uint8_t>>& data,
                                           const std::string&                     label)
{
    YA_CORE_ASSERT(static_cast<uint32_t>(data.size()) == width * height,
                   "Pixel data size does not match width * height");

    const TextureMemoryView memory{
        .width     = width,
        .height    = height,
        .channels  = 4,
        .format    = EFormat::R8G8B8A8_UNORM,
        .data      = data.data(),
        .dataSize  = data.size() * sizeof(ColorRGBA<uint8_t>),
    };
    auto texture = makeTexture(createUploadedImageResource(render, memory, label), label, 4);

    YA_CORE_TRACE("Created texture from RGBA data ({}x{}) label: {}", width, height, label);
    return texture;
}

std::shared_ptr<Texture> Texture::fromData(IRender&           render,
                                           uint32_t           width,
                                           uint32_t           height,
                                           const void*        data,
                                           size_t             dataSize,
                                           EFormat::T         format,
                                           const std::string& label)
{
    const TextureMemoryView memory{
        .width     = width,
        .height    = height,
        .channels  = 4,
        .format    = format,
        .data      = data,
        .dataSize  = dataSize,
    };
    auto texture = makeTexture(createUploadedImageResource(render, memory, label), label, 4);

    YA_CORE_TRACE("Created texture from raw data ({}x{}, format: {}) label: {}",
                  width,
                  height,
                  static_cast<int>(format),
                  label);
    return texture;
}

std::shared_ptr<Texture> Texture::createCubeMap(IRender& render, const CubeMapCreateInfo& ci)
{
    std::array<OwnedCubeMapFace, CubeFace_Count> ownedFaces{};
    CubeMapMemoryView                            memoryCI;
    memoryCI.label        = ci.label;
    memoryCI.flipVertical = ci.flipVertical;

    int width    = -1;
    int height   = -1;
    int channels = -1;

    for (size_t i = 0; i < CubeFace_Count; ++i) {
        stbi_uc* raw = stbi_load(ci.files[i].c_str(), &width, &height, &channels, STBI_rgb_alpha);
        if (!raw) {
            YA_CORE_ERROR("Failed to load cubemap face {}: {}", i, ci.files[i]);
            return nullptr;
        }

        auto& face    = ownedFaces[i];
        face.width    = static_cast<uint32_t>(width);
        face.height   = static_cast<uint32_t>(height);
        face.channels = 4;
        face.format   = EFormat::R8G8B8A8_UNORM;
        face.bytes.resize(static_cast<size_t>(face.width) * face.height * face.channels);
        std::memcpy(face.bytes.data(), raw, face.bytes.size());
        stbi_image_free(raw);

        memoryCI.faces[i] = TextureMemoryView{
            .width    = face.width,
            .height   = face.height,
            .channels = face.channels,
            .format   = face.format,
            .data     = face.bytes.data(),
            .dataSize = face.bytes.size(),
        };
    }

    return createCubeMapFromMemory(render, memoryCI);
}

std::shared_ptr<Texture> Texture::createCubeMapFromMemory(IRender& render, const CubeMapMemoryView& ci)
{
    if (!ci.isValid()) {
        YA_CORE_ERROR("Texture::createCubeMapFromMemory: invalid input");
        return nullptr;
    }

    auto texture = makeTexture(createUploadedImageResource(render, ci), ci.label, ci.faces[0].channels);
    if (!texture || !texture->isValid()) {
        return nullptr;
    }

    return texture;
}

std::shared_ptr<Texture> Texture::createSolidCubeMap(IRender& render, const ColorU8_t& color, const std::string& label)
{
    const std::string textureLabel = label.empty() ? "SolidCubeMap" : label;

    std::array<ColorU8_t, CubeFace_Count> facePixels{};
    facePixels.fill(color);

    CubeMapMemoryView memoryCI;
    memoryCI.label = textureLabel;
    for (size_t i = 0; i < CubeFace_Count; ++i) {
        memoryCI.faces[i] = TextureMemoryView{
            .width    = 1,
            .height   = 1,
            .channels = 4,
            .format   = EFormat::R8G8B8A8_UNORM,
            .data     = &facePixels[i],
            .dataSize = sizeof(ColorU8_t),
        };
    }

    auto texture = makeTexture(createUploadedImageResource(render, memoryCI), textureLabel, 4);
    if (!texture) {
        YA_CORE_ERROR("Failed to upload solid cubemap: {}", textureLabel);
        return nullptr;
    }

    return texture;
}

std::shared_ptr<Texture> Texture::wrap(std::shared_ptr<IImage>     img,
                                       std::shared_ptr<IImageView> view,
                                       const std::string&          label)
{
    YA_CORE_ASSERT(img && view, "Cannot wrap null IImage or IImageView");

    return Texture::from(wrapImageResource(std::move(img), std::move(view), label), label);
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

bool Texture::updateRegion(IRender&   render,
                            uint32_t   x,
                            uint32_t   y,
                            uint32_t   w,
                            uint32_t   h,
                            const void* pixels,
                            uint32_t   baseArrayLayer,
                            uint32_t   layerCount)
{
    if (!resource) {
        YA_CORE_ERROR("Texture::updateRegion({}): texture not valid", _label);
        return false;
    }
    return writeImageRegion(render, *resource, x, y, w, h, pixels, baseArrayLayer, layerCount);
}

bool Texture::updateRegions(IRender& render, const void* pixels, std::span<const RegionUpdate> regions)
{
    if (!resource) {
        YA_CORE_ERROR("Texture::updateRegions({}): texture not valid", _label);
        return false;
    }
    return writeImageRegions(render, *resource, pixels, regions);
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
