#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "Core/Common/AssetId.h"
#include "RHI/Core/Texture.h"

namespace ya
{

using AssetTextureBatchMemoryHandle = uint64_t;

enum class AssetTextureColorSpace
{
    SRGB,
    Linear,
};

enum class AssetTextureSourceKind
{
    Auto,
    LDR,
    HDR,
    Data,
    Compressed,
};

enum class AssetTexturePayloadType
{
    None,
    U8,
    F16,
    F32,
    CompressedBytes,
};

enum class AssetTextureDecodePrecision
{
    Auto,
    U8,
    F16,
    F32,
};

enum class AssetTextureChannelPolicy
{
    Preserve,
    ForceRGBA,
};

enum class AssetTextureUploadStrategy
{
    Direct,
    TranscodeKtx2,
    /// The device cannot sample the source's compressed format, and libktx can decode it: the payload
    /// is decoded on the CPU and uploaded uncompressed. ASTC only -- the one family libktx decodes.
    DecodeAstc,
    Placeholder,
};

enum class AssetTextureTranscodeTarget
{
    None,
    BC7,
    BC3,
    ETC2_RGBA,
    RGBA32,
};

struct AssetTextureFormatTraits
{
    AssetTexturePayloadType     payloadType;
    AssetTextureDecodePrecision decodePrecision;
    uint32_t                    channels;
};

struct AssetTextureSourceInfo
{
    std::string            filepath;
    std::string            ioFilepath;
    std::string            extension;
    uint32_t               width            = 0;
    uint32_t               height           = 0;
    uint32_t               detectedChannels = 0;
    AssetTextureSourceKind detectedKind     = AssetTextureSourceKind::LDR;
    bool                   bIsHDR           = false;
    bool                   bIsCompressed    = false;

    [[nodiscard]] bool isValid() const
    {
        return width > 0 && height > 0;
    }
};

struct AssetResolvedTextureImportSettings
{
    std::string            requestedFilepath;
    AssetTextureSourceInfo sourceInfo;
    AssetTextureColorSpace colorSpace = AssetTextureColorSpace::SRGB;
    AssetTextureSourceKind sourceKind = AssetTextureSourceKind::LDR;
    AssetTextureDecodePrecision decodePrecision = AssetTextureDecodePrecision::U8;
    AssetTextureChannelPolicy channelPolicy = AssetTextureChannelPolicy::ForceRGBA;
    AssetTexturePayloadType payloadType = AssetTexturePayloadType::U8;
    EFormat::T sourceFormat = EFormat::Undefined;
    bool sourceNeedsTranscoding = false;
    bool generateMips = true;
    EFormat::T resolvedFormat = EFormat::R8G8B8A8_UNORM;
    uint32_t resolvedChannels = 4;
    AssetTextureUploadStrategy uploadStrategy = AssetTextureUploadStrategy::Direct;
    AssetTextureTranscodeTarget transcodeTarget = AssetTextureTranscodeTarget::None;
    std::string diagnostic;

    [[nodiscard]] bool isHDR() const
    {
        return sourceKind == AssetTextureSourceKind::HDR;
    }
};

struct AssetTextureMemoryBlock
{
    std::string                        filepath;
    uint32_t                           width       = 0;
    uint32_t                           height      = 0;
    uint32_t                           channels    = 4;
    uint32_t                           mipLevels   = 1;
    bool                               generateMipmaps = false;
    EFormat::T                         format      = EFormat::R8G8B8A8_UNORM;
    AssetTexturePayloadType            payloadType = AssetTexturePayloadType::None;
    AssetResolvedTextureImportSettings importSettings;
    std::string                        error;
    std::vector<uint8_t>               bytes;

    [[nodiscard]] bool isValid() const
    {
        return !bytes.empty() && width > 0 && height > 0;
    }

    [[nodiscard]] size_t dataSize() const
    {
        return bytes.size();
    }

    [[nodiscard]] const void* data() const
    {
        return bytes.empty() ? nullptr : bytes.data();
    }
};

struct AssetTextureBatchMemory
{
    std::vector<AssetTextureMemoryBlock> textures;

    [[nodiscard]] bool isValid() const
    {
        if (textures.empty()) {
            return false;
        }

        for (const auto& texture : textures) {
            if (!texture.isValid()) {
                return false;
            }
        }

        return true;
    }
};

using AssetTextureReadyCallback = std::function<void(const std::shared_ptr<Texture>&)>;
using AssetTextureBatchReadyCallback = std::function<void(const std::vector<std::shared_ptr<Texture>>&)>;
/// Fires on the game thread once a CPU batch decode has been stored and can
/// be consumed. The argument is the handle passed to consumeTextureBatchMemory.
using AssetTextureBatchMemoryReadyCallback = std::function<void(AssetTextureBatchMemoryHandle)>;

struct AssetTextureLoadRequest
{
    std::string               filepath;
    // Source spelling used by the asset reference. filepath is the Derived
    // payload actually decoded; sourcePath is the invalidation/hot-reload key.
    std::string               sourcePath;
    std::string               name;
    AssetTextureReadyCallback onReady;
    // Decode/format hint for path-based loads. Asset loads derive it from the
    // asset metadata; colorSpace is part of effectiveSettingsHash and is not a
    // separate identity key.
    AssetTextureColorSpace    colorSpace = AssetTextureColorSpace::SRGB;
    // Identity-based loads carry the asset UUID plus the effective import
    // settings digest. That pair is the whole GPU texture key; colorSpace is
    // already inside the digest.
    AssetId                   assetId{};
    std::string               effectiveSettingsHash;
};

struct AssetTextureBatchLoadRequest
{
    std::vector<std::string>     filepaths;
    AssetTextureBatchReadyCallback onDone;
    AssetTextureColorSpace         colorSpace = AssetTextureColorSpace::SRGB;
};

struct AssetTextureBatchMemoryLoadRequest
{
    std::vector<std::string>                filepaths;
    AssetTextureColorSpace                  colorSpace = AssetTextureColorSpace::SRGB;
    AssetTextureBatchMemoryReadyCallback    onReady;
};

} // namespace ya
