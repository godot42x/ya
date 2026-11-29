#pragma once

#include "Core/Common/RetainedResource.h"
#include "RHI/Core/RenderResourceFactory.h"
#include "RHI/Core/TextureCreateInfo.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace ya
{

struct IRender;

struct ImageResourceDesc
{
    ImageCreateInfo     image;
    ImageViewCreateInfo defaultView;
};

struct ImageResource
{
    std::string                     label;
    ImageResourceDesc               desc{};
    std::shared_ptr<IImage>         image;
    std::shared_ptr<IImageView>     defaultView;
    std::vector<RetainedResource>   retainedResources;

    [[nodiscard]] const std::string& getLabel() const { return label; }
    [[nodiscard]] const ImageResourceDesc& getDesc() const { return desc; }
    [[nodiscard]] IImage* getImage() const { return image.get(); }
    [[nodiscard]] IImageView* getImageView() const { return defaultView.get(); }
    [[nodiscard]] std::shared_ptr<IImage> getImageShared() const { return image; }
    [[nodiscard]] std::shared_ptr<IImageView> getImageViewShared() const { return defaultView; }
    [[nodiscard]] const std::vector<RetainedResource>& getRetainedResources() const { return retainedResources; }
    [[nodiscard]] uint32_t getWidth() const { return image ? image->getWidth() : 0; }
    [[nodiscard]] uint32_t getHeight() const { return image ? image->getHeight() : 0; }
    [[nodiscard]] EFormat::T getFormat() const { return image ? image->getFormat() : EFormat::Undefined; }
    [[nodiscard]] Extent2D getExtent() const
    {
        return image ? Extent2D{.width = image->getWidth(), .height = image->getHeight()} : Extent2D{};
    }
    [[nodiscard]] bool isValid() const { return image && defaultView; }
};

// ---- storage creation: the single entry ----
//
// An image that can be sampled, used as a render target or read back is
// created here and nowhere else (RENDER-AUTH-02). Everything below fills or
// re-views the storage this creates.

[[nodiscard]] YA_RHI_API std::shared_ptr<ImageResource> createImageResource(
    IRenderResourceFactory& factory,
    const ImageResourceDesc& desc);

[[nodiscard]] YA_RHI_API std::shared_ptr<ImageResource> createImageResource(
    IRenderResourceFactory& factory,
    const ImageResourceCreateInfo& ci);

[[nodiscard]] YA_RHI_API std::shared_ptr<ImageResource> createImageResource(
    IRender& render,
    const ImageResourceDesc& desc);

[[nodiscard]] YA_RHI_API std::shared_ptr<ImageResource> createImageResource(
    IRender& render,
    const ImageResourceCreateInfo& ci);

[[nodiscard]] YA_RHI_API std::shared_ptr<ImageResource> wrapImageResource(
    std::shared_ptr<IImage> image,
    std::shared_ptr<IImageView> view,
    const std::string& label = "");

// ---- upload / write verbs ----
//
// Pixels enter an image through these verbs. They never create storage: the
// caller passes a resource made by createImageResource (or wrapImageResource).

/// One tightly packed level chain of pixels for an image being filled.
///
/// dataSize == 0 means "the base level only, baseLevelDataSize() bytes at
/// data"; with mipLevels > 1 and a non-zero size the chain is assumed packed
/// level after level from data.
struct TextureMemoryView
{
    uint32_t    width     = 0;
    uint32_t    height    = 0;
    uint32_t    channels  = 4;
    uint32_t    mipLevels = 1;
    bool        generateMipmaps = false;
    EFormat::T  format    = EFormat::R8G8B8A8_UNORM;
    const void* data      = nullptr;
    size_t      dataSize  = 0;

    [[nodiscard]] size_t baseLevelDataSize() const
    {
        const auto blockExtent = EFormat::getCompressedBlockExtent(format);
        const bool bCompressed = EFormat::isBlockCompressed(format);
        const size_t blocksX = bCompressed
                                   ? (static_cast<size_t>(width) + blockExtent.width - 1) / blockExtent.width
                                   : width;
        const size_t blocksY = bCompressed
                                   ? (static_cast<size_t>(height) + blockExtent.height - 1) / blockExtent.height
                                   : height;
        return blocksX * blocksY * EFormat::getPixelSize(format);
    }

    [[nodiscard]] bool isValid() const
    {
        return data != nullptr && width > 0 && height > 0 &&
               dataSize >= baseLevelDataSize();
    }
};

/// Six face views of one size/format, uploaded in a single submit.
struct CubeMapMemoryView
{
    std::string                                   label;
    std::array<TextureMemoryView, CubeFace_Count> faces{};
    bool                                          flipVertical = false;

    [[nodiscard]] bool isValid() const
    {
        if (!faces[0].isValid()) {
            return false;
        }

        const auto width    = faces[0].width;
        const auto height   = faces[0].height;
        const auto channels = faces[0].channels;
        const auto format   = faces[0].format;

        for (const auto& face : faces) {
            if (!face.isValid()) {
                return false;
            }

            if (face.width != width || face.height != height ||
                face.channels != channels || face.format != format) {
                return false;
            }
        }

        return true;
    }
};

/// Desc of the 2D image uploadImageResource() fills: Sampled | TransferDst,
/// plus TransferSrc when GPU mip generation applies. Pure: this is the one
/// place that decides mip count and usage for an uploaded texture, and it
/// creates nothing.
[[nodiscard]] YA_RHI_API ImageResourceDesc makeTextureImageResourceDesc(
    const IRender& render,
    const TextureMemoryView& memory,
    std::string label);

/// Cube variant of makeTextureImageResourceDesc: six array layers,
/// CubeCompatible, one-level cube default view.
[[nodiscard]] YA_RHI_API ImageResourceDesc makeCubeMapImageResourceDesc(
    const TextureMemoryView& face,
    std::string label);

/// Copies memory into an existing image resource (declared with the mip count
/// and usage makeTextureImageResourceDesc produced) and leaves it readable.
///
/// Generates the mip chain when memory asks for it and the device supports it;
/// when generation falls back to the base level the default view is rebuilt to
/// cover only the levels that landed. Returns false when recording fails.
[[nodiscard]] YA_RHI_API bool uploadImageResource(
    IRender& render,
    ImageResource& resource,
    const TextureMemoryView& memory);

/// Copies the six faces of faces into an existing cube image resource and
/// leaves it readable. One staging buffer, one submit.
[[nodiscard]] YA_RHI_API bool uploadCubeMapImageResource(
    IRender& render,
    ImageResource& resource,
    const CubeMapMemoryView& faces);

/// One in-place sub-rectangle write into an already uploaded image.
struct ImageRegionWrite
{
    uint32_t x               = 0;
    uint32_t y               = 0;
    uint32_t w               = 0;
    uint32_t h               = 0;
    size_t   offset          = 0; // byte offset of this rect's pixels within the batch's pixels
    uint32_t baseArrayLayer  = 0;
    uint32_t layerCount      = 1;
};

/// Writes one sub-rectangle in place (no image recreation, no mip
/// regeneration). Pixels are tightly packed rows of w * pixelSize bytes.
[[nodiscard]] YA_RHI_API bool writeImageRegion(
    IRender& render,
    ImageResource& resource,
    uint32_t x,
    uint32_t y,
    uint32_t w,
    uint32_t h,
    const void* pixels,
    uint32_t baseArrayLayer = 0,
    uint32_t layerCount = 1);

/// Batched writeImageRegion: all rects share one staging buffer, one layout
/// transition and one submit.
[[nodiscard]] YA_RHI_API bool writeImageRegions(
    IRender& render,
    ImageResource& resource,
    const void* pixels,
    std::span<const ImageRegionWrite> writes);

/// 8x8 magenta/black checkerboard shown in place of a texture that could not be
/// created. Returns nullptr only when even that cannot be allocated.
[[nodiscard]] YA_RHI_API std::shared_ptr<ImageResource> missingTextureImageResource(
    IRender& render,
    const std::string& label);

/// createImageResource + uploadImageResource for a texture that starts empty.
/// Falls back to missingTextureImageResource when either step fails, so a
/// caller never binds a null image in place of a texture that failed to upload.
/// Returns nullptr when memory itself is invalid.
[[nodiscard]] YA_RHI_API std::shared_ptr<ImageResource> createUploadedImageResource(
    IRender& render,
    const TextureMemoryView& memory,
    std::string label);

/// Cube variant of createUploadedImageResource. Returns nullptr on failure
/// (callers keep their own fallback cube).
[[nodiscard]] YA_RHI_API std::shared_ptr<ImageResource> createUploadedImageResource(
    IRender& render,
    const CubeMapMemoryView& faces);

} // namespace ya
