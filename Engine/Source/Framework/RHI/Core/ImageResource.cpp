#include "RHI/Core/ImageResource.h"

#include "RHI/Core/Buffer.h"
#include "RHI/Core/CommandBuffer.h"
#include "RHI/Core/Image.h"
#include "RHI/Core/TextureUploadService.h"
#include "RHI/Render.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <format>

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
    // Stated array intent wins, including the one-layer page: layerCount alone would resolve it to
    // View2D, and a sampler2DArray cannot sample that.
    if (ci.isArrayTexture) {
        return EImageViewType::View2DArray;
    }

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
    const bool bCube = ci.layerCount == 6 && !ci.isDepth && !ci.isArrayTexture;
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
            .isArrayTexture = ci.isArrayTexture,
            .samples     = ci.samples,
            .usage       = ci.usage,
            .initialLayout = EImageLayout::Undefined,
            .flags       = bCube ? EImageCreateFlag::CubeCompatible : EImageCreateFlag::None,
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

IRenderResourceFactory& resourceFactoryOf(IRender& render)
{
    auto* factory = render.getResourceFactory();
    YA_CORE_ASSERT(factory, "Render resource factory is not available");
    return *factory;
}

struct TextureImageLayout
{
    uint32_t mipLevels       = 1;
    bool     generateMipmaps = false;
};

/// The one place that decides how many levels an uploaded 2D texture declares, and with which
/// reduction: a caller-supplied chain stays as given, an explicit generate request asks for the
/// full chain only when the device can build it. The automatic path picks LinearBlit because it is
/// the one mode both backends implement identically -- asking for Box here would only be refused.
TextureImageLayout resolveTextureImageLayout(const IRender& render, const TextureMemoryView& memory)
{
    const bool generateMipmaps = memory.generateMipmaps && memory.mipLevels == 1 &&
                                 render.supportsMipGeneration(memory.format, EMipGenerationMode::LinearBlit);
    return TextureImageLayout{
        .mipLevels       = generateMipmaps
                               ? static_cast<uint32_t>(std::bit_width(std::max(memory.width, memory.height)))
                               : memory.mipLevels,
        .generateMipmaps = generateMipmaps,
    };
}

std::array<uint8_t, 8 * 8 * 4> buildMissingTexturePixels()
{
    constexpr uint32_t size = 8;
    std::array<uint8_t, size * size * 4> pixels{};
    for (uint32_t y = 0; y < size; ++y) {
        for (uint32_t x = 0; x < size; ++x) {
            const size_t index  = (static_cast<size_t>(y) * size + x) * 4;
            const bool   purple = (x + y) % 2 == 0;
            pixels[index + 0]   = 255;
            pixels[index + 1]   = 0;
            pixels[index + 2]   = purple ? 255 : 0;
            pixels[index + 3]   = 255;
        }
    }
    return pixels;
}

bool copyFaceToStaging(uint8_t*                 dst,
                       const TextureMemoryView& face,
                       size_t                   faceSize,
                       bool                     flipVertical)
{
    if (!dst || !face.isValid() || face.dataSize < faceSize) {
        return false;
    }

    const auto* src = static_cast<const uint8_t*>(face.data);
    if (!flipVertical) {
        std::memcpy(dst, src, faceSize);
        return true;
    }

    if (face.height == 0 || faceSize % face.height != 0) {
        YA_CORE_ERROR("Cubemap face row stride is invalid");
        return false;
    }

    const size_t rowSize = faceSize / face.height;
    for (uint32_t row = 0; row < face.height; ++row) {
        const uint32_t srcRow = face.height - 1 - row;
        std::memcpy(dst + row * rowSize, src + srcRow * rowSize, rowSize);
    }

    return true;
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

std::shared_ptr<ImageResource> createImageResource(IRender& render, const ImageResourceDesc& desc)
{
    return createImageResource(resourceFactoryOf(render), desc);
}

std::shared_ptr<ImageResource> createImageResource(IRender& render, const ImageResourceCreateInfo& ci)
{
    return createImageResource(resourceFactoryOf(render), ci);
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

ImageResourceDesc makeTextureImageResourceDesc(
    const IRender& render,
    const TextureMemoryView& memory,
    std::string label)
{
    const auto     layout = resolveTextureImageLayout(render, memory);
    const uint32_t usage  = static_cast<uint32_t>(EImageUsage::Sampled) |
                           static_cast<uint32_t>(EImageUsage::TransferDst) |
                           (layout.generateMipmaps ? static_cast<uint32_t>(EImageUsage::TransferSrc) : 0u);

    return ImageResourceDesc{
        .image = ImageCreateInfo{
            .label = std::format("Texture_Image_{}", label),
            .format = memory.format,
            .extent = {
                .width  = memory.width,
                .height = memory.height,
                .depth  = 1,
            },
            .mipLevels     = layout.mipLevels,
            .arrayLayers   = 1,
            .samples       = ESampleCount::Sample_1,
            .usage         = static_cast<EImageUsage::T>(usage),
            .initialLayout = EImageLayout::Undefined,
        },
        .defaultView = ImageViewCreateInfo{
            .label       = std::format("Texture_ImageView_{}", label),
            .viewType    = EImageViewType::View2D,
            .aspectFlags = EImageAspect::Color,
            .levelCount  = layout.mipLevels,
        },
    };
}

ImageResourceDesc makeCubeMapImageResourceDesc(const TextureMemoryView& face, std::string label)
{
    return ImageResourceDesc{
        .image = ImageCreateInfo{
            .label = std::format("CubeMap_{}", label),
            .format = face.format,
            .extent = {
                .width  = face.width,
                .height = face.height,
                .depth  = 1,
            },
            .mipLevels     = 1,
            .arrayLayers   = CubeFace_Count,
            .samples       = ESampleCount::Sample_1,
            .usage         = static_cast<EImageUsage::T>(EImageUsage::Sampled | EImageUsage::TransferDst),
            .initialLayout = EImageLayout::Undefined,
            .flags         = EImageCreateFlag::CubeCompatible,
        },
        .defaultView = ImageViewCreateInfo{
            .label       = std::format("CubeMap_ImageView_{}", label),
            .viewType    = EImageViewType::ViewCube,
            .aspectFlags = EImageAspect::Color,
            .layerCount  = CubeFace_Count,
        },
    };
}

bool uploadImageResource(IRender& render, ImageResource& resource, const TextureMemoryView& memory)
{
    const std::string& label = resource.label;

    if (!resource.image || !resource.image->getHandle()) {
        YA_CORE_ERROR("uploadImageResource('{}'): image resource has no image", label);
        return false;
    }
    if (!memory.isValid()) {
        YA_CORE_ERROR("uploadImageResource('{}'): invalid texture memory", label);
        return false;
    }

    const EFormat::T format     = resource.getFormat();
    const uint32_t   texWidth   = memory.width;
    const uint32_t   texHeight  = memory.height;
    const uint32_t   mipLevels  = memory.mipLevels;
    const bool bGenerateMipmaps = resolveTextureImageLayout(render, memory).generateMipmaps;

    uint64_t imageSize = 0;
    if (memory.dataSize > 0) {
        imageSize = memory.dataSize;
    }
    else {
        const size_t pixelSize = EFormat::getPixelSize(format);
        imageSize              = pixelSize * texWidth * texHeight;
    }

    auto& resourceFactory = resourceFactoryOf(render);

    std::shared_ptr<IBuffer> stagingBuffer = resourceFactory.createBuffer(
        BufferCreateInfo{
            .label       = std::format("StagingBuffer_{}", label),
            .usage       = EBufferUsage::TransferSrc,
            .data        = const_cast<void*>(memory.data),
            .size        = static_cast<uint32_t>(imageSize),
            .memoryUsage = EMemoryUsage::CpuToGpu,
        });

    std::vector<BufferImageCopy> regions;
    const bool                   isCompressed = EFormat::isBlockCompressed(format);

    if (mipLevels > 1 && memory.dataSize > 0) {
        uint64_t     bufferOffset   = 0;
        uint32_t     currentWidth   = texWidth;
        uint32_t     currentHeight  = texHeight;
        const auto   blockExtent    = EFormat::getCompressedBlockExtent(format);

        for (uint32_t level = 0; level < mipLevels; level++) {
            currentWidth  = std::max(currentWidth, 1u);
            currentHeight = std::max(currentHeight, 1u);

            const uint32_t pixelOrBlockSize = static_cast<uint32_t>(EFormat::getPixelSize(format));
            const uint32_t blocksX = isCompressed ? (currentWidth + blockExtent.width - 1) / blockExtent.width : currentWidth;
            const uint32_t blocksY = isCompressed ? (currentHeight + blockExtent.height - 1) / blockExtent.height : currentHeight;
            const uint64_t levelSize = static_cast<uint64_t>(blocksX) *
                                       static_cast<uint64_t>(blocksY) *
                                       static_cast<uint64_t>(pixelOrBlockSize);

            if (bufferOffset + levelSize > imageSize) {
                YA_CORE_ERROR("Mip level {} data exceeds buffer size: {} > {}",
                              level,
                              bufferOffset + levelSize,
                              imageSize);
                break;
            }

            regions.push_back(BufferImageCopy{
                .bufferOffset      = bufferOffset,
                .bufferRowLength   = 0,
                .bufferImageHeight = 0,
                .imageSubresource  = {
                     .aspectMask     = EImageAspect::Color,
                     .mipLevel       = level,
                     .baseArrayLayer = 0,
                     .layerCount     = 1,
                },
                .imageOffsetX      = 0,
                .imageOffsetY      = 0,
                .imageOffsetZ      = 0,
                .imageExtentWidth  = currentWidth,
                .imageExtentHeight = currentHeight,
                .imageExtentDepth  = 1,
            });

            bufferOffset += levelSize;
            currentWidth /= 2;
            currentHeight /= 2;
        }
    }
    else {
        regions.push_back(BufferImageCopy{
            .bufferOffset      = 0,
            .bufferRowLength   = 0,
            .bufferImageHeight = 0,
            .imageSubresource  = {
                 .aspectMask     = EImageAspect::Color,
                 .mipLevel       = 0,
                 .baseArrayLayer = 0,
                 .layerCount     = 1,
            },
            .imageOffsetX      = 0,
            .imageOffsetY      = 0,
            .imageOffsetZ      = 0,
            .imageExtentWidth  = texWidth,
            .imageExtentHeight = texHeight,
            .imageExtentDepth  = 1,
        });
    }

    TextureUploadService uploadService;
    uint32_t             uploadedMipLevels = resource.image->getMipLevels();
    if (!uploadService.upload(
            render,
            TextureUploadRequest{
                .image            = resource.image,
                .staging          = stagingBuffer,
                .regions          = std::move(regions),
                .bGenerateMipmaps = bGenerateMipmaps,
                .finalLayout      = EImageLayout::ShaderReadOnlyOptimal,
                .label            = std::format("{}:{}x{}:mips{}", label, texWidth, texHeight, mipLevels),
            },
            &uploadedMipLevels)) {
        YA_CORE_ERROR("Failed to upload texture: {} (format: {}, {}x{})",
                      label,
                      static_cast<int>(format),
                      texWidth,
                      texHeight);
        return false;
    }

    // The default view was declared together with the image, before the upload
    // could know how many levels it would really fill. Keep it covering exactly
    // the uploaded chain (base level only when GPU mip generation fell back).
    if (uploadedMipLevels != resource.desc.defaultView.levelCount) {
        ImageViewCreateInfo viewCI = resource.desc.defaultView;
        viewCI.levelCount          = uploadedMipLevels;
        auto imageView             = resourceFactory.createImageView(resource.image, viewCI);
        if (!imageView || !imageView->getHandle()) {
            YA_CORE_ERROR("Failed to create image view for texture: {} (format: {}, {}x{})",
                          label,
                          static_cast<int>(format),
                          texWidth,
                          texHeight);
            return false;
        }
        resource.desc.defaultView = viewCI;
        resource.defaultView      = std::move(imageView);
    }

    return true;
}

bool uploadCubeMapImageResource(IRender& render, ImageResource& resource, const CubeMapMemoryView& faces)
{
    const std::string& label = resource.label;

    if (!resource.image || !resource.image->getHandle()) {
        YA_CORE_ERROR("uploadCubeMapImageResource('{}'): image resource has no image", label);
        return false;
    }
    if (!faces.isValid()) {
        YA_CORE_ERROR("uploadCubeMapImageResource('{}'): invalid faces", label);
        return false;
    }

    const uint64_t faceSize  = static_cast<uint64_t>(faces.faces[0].baseLevelDataSize());
    const uint64_t totalSize = faceSize * CubeFace_Count;

    std::vector<uint8_t> stagingData(static_cast<size_t>(totalSize));
    for (size_t i = 0; i < CubeFace_Count; ++i) {
        if (!copyFaceToStaging(stagingData.data() + (i * faceSize),
                               faces.faces[i],
                               static_cast<size_t>(faceSize),
                               faces.flipVertical)) {
            return false;
        }
    }

    auto& resourceFactory = resourceFactoryOf(render);

    std::shared_ptr<IBuffer> stagingBuffer = resourceFactory.createBuffer(
        BufferCreateInfo{
            .label       = std::format("StagingBuffer_CubeMap_{}", label),
            .usage       = EBufferUsage::TransferSrc,
            .data        = stagingData.data(),
            .size        = static_cast<uint32_t>(totalSize),
            .memoryUsage = EMemoryUsage::CpuToGpu,
        });

    ImageSubresourceRange cubeRange{
        .aspectMask     = EImageAspect::Color,
        .baseMipLevel   = 0,
        .levelCount     = 1,
        .baseArrayLayer = 0,
        .layerCount     = CubeFace_Count,
    };

    // The staging buffer holds the six faces back to back. A multi-layer copy is one
    // region: the backend layer walk owns the per-layer source stride.
    std::vector<BufferImageCopy> regions{BufferImageCopy{
        .bufferOffset      = 0,
        .bufferRowLength   = 0,
        .bufferImageHeight = 0,
        .imageSubresource  = {
             .aspectMask     = EImageAspect::Color,
             .mipLevel       = 0,
             .baseArrayLayer = 0,
             .layerCount     = CubeFace_Count,
        },
        .imageOffsetX      = 0,
        .imageOffsetY      = 0,
        .imageOffsetZ      = 0,
        .imageExtentWidth  = faces.faces[0].width,
        .imageExtentHeight = faces.faces[0].height,
        .imageExtentDepth  = 1,
    }};

    TextureUploadService uploadService;
    if (!uploadService.upload(
            render,
            TextureUploadRequest{
                .image   = resource.image,
                .staging = stagingBuffer,
                .regions = std::move(regions),
                .uploadRange   = cubeRange,
                .finalizeRange = cubeRange,
                .finalLayout   = EImageLayout::ShaderReadOnlyOptimal,
                .label         = std::format("CubeMapUpload:{}:{}x{}",
                                     label,
                                     faces.faces[0].width,
                                     faces.faces[0].height),
            })) {
        YA_CORE_ERROR("Failed to upload cubemap: {}", label);
        return false;
    }

    return true;
}

bool writeImageRegion(IRender&   render,
                      ImageResource& resource,
                      uint32_t   x,
                      uint32_t   y,
                      uint32_t   w,
                      uint32_t   h,
                      const void* pixels,
                      uint32_t   baseArrayLayer,
                      uint32_t   layerCount)
{
    const std::string& label = resource.label;

    if (!resource.isValid()) {
        YA_CORE_ERROR("writeImageRegion({}): image resource not valid", label);
        return false;
    }
    if (x + w > resource.getWidth() || y + h > resource.getHeight()) {
        YA_CORE_ERROR("writeImageRegion({}): rect {}x{}+{}x{} out of bounds {}x{}",
                      label, x, y, w, h, resource.getWidth(), resource.getHeight());
        return false;
    }
    if (layerCount == 0) {
        YA_CORE_ERROR("writeImageRegion({}): layerCount must be >= 1", label);
        return false;
    }
    const uint32_t arrayLayers = resource.image ? resource.image->getArrayLayers() : 1;
    if (baseArrayLayer + layerCount > arrayLayers) {
        YA_CORE_ERROR("writeImageRegion({}): layers [{}..{}) exceed image arrayLayers {}",
                      label, baseArrayLayer, baseArrayLayer + layerCount, arrayLayers);
        return false;
    }
    if (!pixels || w == 0 || h == 0) {
        return false;
    }

    const size_t pixelSize = EFormat::getPixelSize(resource.getFormat());
    const size_t rowBytes  = static_cast<size_t>(w) * pixelSize;
    const size_t dataSize  = rowBytes * h;
    const std::vector<uint8_t> stagingData(static_cast<const uint8_t*>(pixels),
                                           static_cast<const uint8_t*>(pixels) + dataSize);

    auto& resourceFactory = resourceFactoryOf(render);
    auto  staging         = resourceFactory.createBuffer(BufferCreateInfo{
        .label  = std::format("StagingBuffer_Region_{}:{}x{}+{}x{}", label, x, y, w, h),
        .usage  = EBufferUsage::TransferSrc,
        .data   = const_cast<void*>(static_cast<const void*>(stagingData.data())),
        .size   = static_cast<uint32_t>(dataSize),
    });
    if (!staging || !staging->getHandle()) {
        YA_CORE_ERROR("writeImageRegion({}): failed to create staging buffer", label);
        return false;
    }

    const BufferImageCopy region{
        .bufferOffset      = 0,
        .bufferRowLength   = 0,
        .bufferImageHeight = 0,
        .imageSubresource  = {
             .aspectMask     = EImageAspect::Color,
             .mipLevel       = 0,
             .baseArrayLayer = baseArrayLayer,
             .layerCount     = layerCount,
        },
        .imageOffsetX      = static_cast<int32_t>(x),
        .imageOffsetY      = static_cast<int32_t>(y),
        .imageOffsetZ      = 0,
        .imageExtentWidth  = w,
        .imageExtentHeight = h,
        .imageExtentDepth  = 1,
    };

    TextureUploadService uploadService;
    return uploadService.updateRegion(render, TextureRegionUpdateRequest{
                                                 .image  = resource.image,
                                                 .staging = staging,
                                                 .region = region,
                                                 .label  = std::format("{}:{}x{}+{}x{}", label, x, y, w, h),
                                             });
}

bool writeImageRegions(IRender&                          render,
                       ImageResource&                    resource,
                       const void*                       pixels,
                       std::span<const ImageRegionWrite> writes)
{
    const std::string& label = resource.label;

    if (!resource.isValid()) {
        YA_CORE_ERROR("writeImageRegions({}): image resource not valid", label);
        return false;
    }
    if (writes.empty()) {
        return false;
    }
    if (!pixels) {
        return false;
    }

    const uint32_t               arrayLayers = resource.image ? resource.image->getArrayLayers() : 1;
    std::vector<BufferImageCopy> bics;
    bics.reserve(writes.size());
    for (const auto& r : writes) {
        if (r.w == 0 || r.h == 0) {
            continue;
        }
        if (r.x + r.w > resource.getWidth() || r.y + r.h > resource.getHeight()) {
            YA_CORE_ERROR("writeImageRegions({}): rect {}x{}+{}x{} out of bounds {}x{}",
                          label, r.x, r.y, r.w, r.h, resource.getWidth(), resource.getHeight());
            return false;
        }
        if (r.layerCount == 0 || r.baseArrayLayer + r.layerCount > arrayLayers) {
            YA_CORE_ERROR("writeImageRegions({}): layers [{}..{}) exceed arrayLayers {}",
                          label, r.baseArrayLayer, r.baseArrayLayer + r.layerCount, arrayLayers);
            return false;
        }
        bics.push_back(BufferImageCopy{
            .bufferOffset      = static_cast<uint32_t>(r.offset),
            .bufferRowLength   = 0,
            .bufferImageHeight = 0,
            .imageSubresource  = {
                 .aspectMask     = EImageAspect::Color,
                 .mipLevel       = 0,
                 .baseArrayLayer = r.baseArrayLayer,
                 .layerCount     = r.layerCount,
            },
            .imageOffsetX      = static_cast<int32_t>(r.x),
            .imageOffsetY      = static_cast<int32_t>(r.y),
            .imageOffsetZ      = 0,
            .imageExtentWidth  = r.w,
            .imageExtentHeight = r.h,
            .imageExtentDepth  = 1,
        });
    }
    if (bics.empty()) {
        return false;
    }

    // Staging size only needs to cover the last byte referenced by any region.
    const size_t pixelSize = EFormat::getPixelSize(resource.getFormat());
    size_t       maxEnd    = 0;
    for (const auto& r : writes) {
        const size_t end = r.offset + static_cast<size_t>(r.w) * r.h * pixelSize;
        maxEnd           = std::max(maxEnd, end);
    }
    auto& resourceFactory = resourceFactoryOf(render);
    auto  staging         = resourceFactory.createBuffer(BufferCreateInfo{
        .label  = std::format("StagingBuffer_Regions_{}", label),
        .usage  = EBufferUsage::TransferSrc,
        .data   = const_cast<void*>(pixels),
        .size   = static_cast<uint32_t>(maxEnd),
    });
    if (!staging || !staging->getHandle()) {
        YA_CORE_ERROR("writeImageRegions({}): failed to create staging buffer", label);
        return false;
    }

    TextureUploadService uploadService;
    return uploadService.updateRegions(render, TextureRegionUpdateBatch{
                                                    .image   = resource.image,
                                                    .staging = staging,
                                                    .regions = std::move(bics),
                                                    .label   = std::format("{}:regions[{}]", label, writes.size()),
                                                });
}

std::shared_ptr<ImageResource> missingTextureImageResource(IRender& render, const std::string& label)
{
    constexpr uint32_t size   = 8;
    const auto         pixels = buildMissingTexturePixels();

    ImageResourceDesc desc{
        .image = ImageCreateInfo{
            .label  = std::format("Texture_Fallback_{}", label),
            .format = EFormat::R8G8B8A8_UNORM,
            .extent = {
                .width  = size,
                .height = size,
                .depth  = 1,
            },
            .mipLevels     = 1,
            .samples       = ESampleCount::Sample_1,
            .usage         = static_cast<EImageUsage::T>(EImageUsage::Sampled | EImageUsage::TransferDst),
            .initialLayout = EImageLayout::Undefined,
        },
        .defaultView = ImageViewCreateInfo{
            .label       = std::format("Texture_Fallback_ImageView_{}", label),
            .aspectFlags = EImageAspect::Color,
        },
    };

    auto resource = createImageResource(render, desc);
    if (!resource) {
        YA_CORE_ERROR("Failed to create fallback texture!");
        return nullptr;
    }

    const TextureMemoryView memory{
        .width     = size,
        .height    = size,
        .channels  = 4,
        .mipLevels = 1,
        .format    = EFormat::R8G8B8A8_UNORM,
        .data      = pixels.data(),
        .dataSize  = pixels.size(),
    };
    if (!uploadImageResource(render, *resource, memory)) {
        YA_CORE_ERROR("Failed to upload fallback texture for '{}'!", label);
        return nullptr;
    }

    YA_CORE_WARN("Created fallback texture ({}x{}) for: {}", size, size, label);
    return resource;
}

std::shared_ptr<ImageResource> createUploadedImageResource(IRender&                 render,
                                                           const TextureMemoryView& memory,
                                                           std::string              label)
{
    if (!memory.isValid()) {
        YA_CORE_ERROR("createUploadedImageResource: invalid texture memory for '{}'", label);
        return nullptr;
    }

    if (memory.generateMipmaps && !resolveTextureImageLayout(render, memory).generateMipmaps) {
        YA_CORE_WARN("GPU mip generation is not supported for texture '{}' format {}; uploading base level only",
                     label,
                     static_cast<int>(memory.format));
    }

    auto resource = createImageResource(render, makeTextureImageResourceDesc(render, memory, label));
    if (!resource) {
        YA_CORE_ERROR("Failed to create image for texture: {} (format: {}, {}x{})",
                      label,
                      static_cast<int>(memory.format),
                      memory.width,
                      memory.height);
        return missingTextureImageResource(render, label);
    }

    if (!uploadImageResource(render, *resource, memory)) {
        return missingTextureImageResource(render, label);
    }

    return resource;
}

std::shared_ptr<ImageResource> createUploadedImageResource(IRender& render, const CubeMapMemoryView& faces)
{
    if (!faces.isValid()) {
        YA_CORE_ERROR("createUploadedImageResource: invalid cubemap '{}'", faces.label);
        return nullptr;
    }

    auto resource = createImageResource(render, makeCubeMapImageResourceDesc(faces.faces[0], faces.label));
    if (!resource || !uploadCubeMapImageResource(render, *resource, faces)) {
        return nullptr;
    }

    YA_CORE_INFO("Created cubemap: {} ({}x{}x{})", faces.label, resource->getWidth(), resource->getHeight(),
                 static_cast<int>(CubeFace_Count));
    return resource;
}

} // namespace ya
