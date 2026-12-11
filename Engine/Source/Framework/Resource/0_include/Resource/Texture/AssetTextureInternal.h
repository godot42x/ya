#pragma once

#include "Core/Api.h"
#include "Resource/AssetManager.h"
#include "Resource/Core/Meta/AssetMeta.h"

namespace ya::asset_manager_texture_detail
{

std::string toLowerCopy(std::string value);
std::string textureExtension(const std::string& filepath);
bool        isKtxPath(const std::string& filepath);
std::string findCompanionKtx2Path(const std::string& filepath);
std::string resolveTextureIoPath(const std::string& filepath);
uint32_t    textureChannelCount(EFormat::T format);

bool applyKtxResolvedSettings(const std::string& filepath,
                              AssetManager::ResolvedTextureImportSettings& settings);

/// Decodes a resolved texture source to the payload that will be uploaded. Exported because the
/// decode decision (including the ASTC fallback) is observable only from its output, and a test that
/// wants real texels has to run this rather than parse the file again.
YA_RESOURCE_API AssetManager::TextureMemoryBlock decodeTextureToMemory(
    const AssetManager::ResolvedTextureImportSettings& settings);

AssetManager::ETextureColorSpace parseColorSpace(const std::string& raw,
                                                 AssetManager::ETextureColorSpace fallback);
AssetManager::ETextureSourceKind parseSourceKind(const std::string& raw,
                                                 AssetManager::ETextureSourceKind detected);

/// The texture's sampling color space is an import property of the asset, not a
/// property of the material slot that consumes it. An absent setting means the
/// importer default (sRGB); an explicit sidecar setting wins.
inline AssetManager::ETextureColorSpace textureColorSpaceFromMeta(const AssetMeta& meta)
{
    return parseColorSpace(meta.settings.value("colorSpace", std::string{}),
                           AssetManager::ETextureColorSpace::SRGB);
}
AssetManager::ETextureChannelPolicy parseChannelPolicy(const std::string& raw);
AssetManager::ETextureDecodePrecision parseDecodePrecision(const std::string& raw);

} // namespace ya::asset_manager_texture_detail

