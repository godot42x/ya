#include "GameRuntime/Automation/DebugTargetReadback.h"

#include "GameRuntime/Automation/ImageFileWriter.h"

#include "RHI/Core/Buffer.h"
#include "RHI/Core/CommandBuffer.h"
#include "RHI/Core/Image.h"
#include "RHI/Core/RenderResourceFactory.h"
#include "RHI/Render.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

namespace ya
{

namespace
{

uint32_t bytesPerTexel(EFormat::T format)
{
    switch (format) {
    case EFormat::R8_UNORM:
        return 1;
    case EFormat::R8G8B8A8_UNORM:
    case EFormat::R8G8B8A8_SRGB:
    case EFormat::B8G8R8A8_UNORM:
    case EFormat::B8G8R8A8_SRGB:
    case EFormat::R32_SFLOAT:
    case EFormat::D32_SFLOAT:
    case EFormat::D24_UNORM_S8_UINT:
        return 4;
    case EFormat::R16G16B16A16_SFLOAT:
        return 8;
    default:
        return 0;
    }
}

float halfToFloat(uint16_t value)
{
    const uint32_t sign     = (value & 0x8000u) >> 15;
    const uint32_t exponent = (value & 0x7C00u) >> 10;
    const uint32_t mantissa = value & 0x03FFu;
    if (exponent == 0x1Fu) {
        return mantissa == 0 ? (sign != 0 ? -INFINITY : INFINITY) : NAN;
    }
    if (exponent == 0) {
        return 0.0f;
    }
    const float magnitude = std::ldexp(1.0f + static_cast<float>(mantissa) / 1024.0f,
                                       static_cast<int>(exponent) - 15);
    return sign != 0 ? -magnitude : magnitude;
}

unsigned char toByte(float value)
{
    if (!std::isfinite(value)) {
        return 0;
    }
    return static_cast<unsigned char>(std::clamp(value, 0.0f, 1.0f) * 255.0f + 0.5f);
}

void texelToRgba8(const std::byte* texel, EFormat::T format, unsigned char out[4])
{
    switch (format) {
    case EFormat::R8_UNORM: {
        const unsigned char value = std::to_integer<unsigned char>(texel[0]);
        out[0] = out[1] = out[2] = value;
        out[3]                   = 255;
        return;
    }
    case EFormat::R8G8B8A8_UNORM:
    case EFormat::R8G8B8A8_SRGB:
        for (int i = 0; i < 4; ++i) {
            out[i] = std::to_integer<unsigned char>(texel[i]);
        }
        return;
    case EFormat::B8G8R8A8_UNORM:
    case EFormat::B8G8R8A8_SRGB:
        out[0] = std::to_integer<unsigned char>(texel[2]);
        out[1] = std::to_integer<unsigned char>(texel[1]);
        out[2] = std::to_integer<unsigned char>(texel[0]);
        out[3] = std::to_integer<unsigned char>(texel[3]);
        return;
    case EFormat::R32_SFLOAT:
    case EFormat::D32_SFLOAT: {
        float value = 0.0f;
        std::memcpy(&value, texel, sizeof(float));
        out[0] = out[1] = out[2] = toByte(value);
        out[3]                   = 255;
        return;
    }
    case EFormat::D24_UNORM_S8_UINT: {
        uint32_t packed = 0;
        std::memcpy(&packed, texel, sizeof(packed));
        const uint32_t depth = packed & 0x00FFFFFFu;
        out[0] = out[1] = out[2] = static_cast<unsigned char>(depth >> 16);
        out[3]                   = 255;
        return;
    }
    case EFormat::R16G16B16A16_SFLOAT: {
        uint16_t channel[4] = {};
        std::memcpy(channel, texel, sizeof(channel));
        out[0] = toByte(halfToFloat(channel[0]));
        out[1] = toByte(halfToFloat(channel[1]));
        out[2] = toByte(halfToFloat(channel[2]));
        out[3] = 255;
        return;
    }
    default:
        out[0] = out[1] = out[2] = 0;
        out[3]                   = 255;
        return;
    }
}

} // namespace

bool writeImageToPng(IRender& render, IImage& image, EImageAspect::T aspect,
                     const std::string& pngPath, std::string& error, uint32_t layerIndex)
{
    const uint32_t   width      = image.getWidth();
    const uint32_t   height     = image.getHeight();
    const EFormat::T format     = image.getFormat();
    const uint32_t   texelBytes = bytesPerTexel(format);
    if (width == 0 || height == 0) {
        error = "render target has no extent";
        return false;
    }
    if (texelBytes == 0) {
        error = "render target format is not readable yet";
        return false;
    }

    IRenderResourceFactory* factory = render.getResourceFactory();
    if (factory == nullptr) {
        error = "renderer has no resource factory";
        return false;
    }

    BufferCreateInfo bufferInfo{};
    bufferInfo.label       = "DebugTargetReadback";
    bufferInfo.usage       = EBufferUsage::TransferDst;
    bufferInfo.size        = static_cast<uint32_t>(static_cast<uint64_t>(width) * height * texelBytes);
    bufferInfo.memoryUsage = EMemoryUsage::GpuToCpu;
    const std::shared_ptr<IBuffer> readback = factory->createBuffer(bufferInfo);
    if (!readback) {
        error = "could not allocate the readback buffer";
        return false;
    }

    BufferImageCopy region{};
    region.imageSubresource.aspectMask     = static_cast<uint32_t>(aspect);
    region.imageSubresource.mipLevel       = 0;
    region.imageSubresource.baseArrayLayer = layerIndex;
    region.imageSubresource.layerCount     = 1;
    region.imageExtentWidth            = width;
    region.imageExtentHeight           = height;
    region.imageExtentDepth            = 1;

    render.waitIdle();
    ICommandBuffer* commandBuffer = render.beginIsolateCommands("debug target readback");
    if (commandBuffer == nullptr) {
        error = "could not record the readback copy";
        return false;
    }
    commandBuffer->transitionImageLayoutAuto(&image, EImageLayout::TransferSrc);
    commandBuffer->copyImageToBuffer(&image, EImageLayout::TransferSrc, readback.get(), {region});
    // Sampled is where these targets are consumed once the frame has ended; a
    // later pass wanting another layout states it and the tracker starts there.
    commandBuffer->transitionImageLayoutAuto(&image, EImageLayout::ShaderReadOnlyOptimal);
    render.endIsolateCommands(commandBuffer);
    render.waitIdle();

    auto* mapped = readback->map<std::byte>();
    if (mapped == nullptr) {
        error = "could not map the readback buffer";
        return false;
    }

    std::vector<unsigned char> rgba(static_cast<size_t>(width) * height * 4);
    for (uint32_t y = 0; y < height; ++y) {
        for (uint32_t x = 0; x < width; ++x) {
            const std::byte* texel = mapped + (static_cast<size_t>(y) * width + x) * texelBytes;
            texelToRgba8(texel, format, rgba.data() + (static_cast<size_t>(y) * width + x) * 4);
        }
    }
    readback->unmap();

    // The buffer is the interface: the writer encodes and the VFS does the write.
    return writePngFile(pngPath,
                        ImagePixels{
                            .width       = width,
                            .height      = height,
                            .channels    = 4,
                            .data        = rgba.data(),
                            .strideBytes = static_cast<int>(width) * 4,
                        },
                        error);
}

} // namespace ya
