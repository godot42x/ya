#pragma once

#include "Core/Log.h"
#include "Core/Common/AssetRef.h"
#include "Core/System/VirtualFileSystem.h"
#include "Resource/Core/Model/ImportedModelData.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <string>
#include <string_view>

namespace ya::model_importer::detail
{

inline bool containsInsensitive(std::string_view text, std::string_view token)
{
    return std::search(
               text.begin(), text.end(), token.begin(), token.end(), [](char lhs, char rhs)
               { return static_cast<char>(std::tolower(static_cast<unsigned char>(lhs))) ==
                        static_cast<char>(std::tolower(static_cast<unsigned char>(rhs))); }) != text.end();
}

inline std::string getNormalizedModelExtension(const std::string& filepath)
{
    std::string extension = std::filesystem::path(filepath).extension().string();
    std::ranges::transform(extension,
                           extension.begin(),
                           [](unsigned char ch)
                           { return static_cast<char>(std::tolower(ch)); });
    return extension;
}

inline bool isGltfPath(const std::string& filepath)
{
    const std::string extension = getNormalizedModelExtension(filepath);
    return extension == ".gltf" || extension == ".glb";
}

inline std::string normalizeImportedPathString(std::string_view path)
{
    std::string normalized(path);
    std::replace(normalized.begin(), normalized.end(), '\\', '/');

    // A declaration is `<mount>://<relative>`: the table owns its form, so a filesystem
    // normalisation here would collapse `//` and turn a readable spelling into `Mount:/...`.
    if (normalized.find("://") != std::string::npos) {
        return normalized;
    }

    return std::filesystem::path(normalized).lexically_normal().generic_string();
}

inline std::string normalizeImportedAssetPath(std::string_view path)
{
    return canonicalizeAssetPath(normalizeImportedPathString(path));
}

inline std::string resolveImportedIoPath(std::string_view path)
{
    const auto normalizedPath = normalizeImportedAssetPath(path);
    if (auto* vfs = VirtualFileSystem::get()) {
        const auto translatedPath = vfs->translatePath(normalizedPath);
        if (!translatedPath.empty()) {
            return translatedPath.lexically_normal().generic_string();
        }
    }

    return std::filesystem::path(normalizedPath).lexically_normal().generic_string();
}

inline bool isMountedAssetPath(std::string_view path)
{
    // One form only: a declaration is `<mount>://<relative>`. Anything else is a disk path.
    return path.find("://") != std::string_view::npos;
}

inline bool isProjectRelativeAssetPath(std::string_view path)
{
    return path == "Content" || path.starts_with("Content/") ||
           path == "Engine" || path.starts_with("Engine/");
}

inline CoordinateSystem inferCoordSystemFromExtensionHeuristic(const std::string& filepath)
{
    const std::string extension = getNormalizedModelExtension(filepath);

    if (extension == ".gltf" || extension == ".glb" ||
        extension == ".obj" || extension == ".dae" || extension == ".collada" ||
        extension == ".blend" || extension == ".3ds" || extension == ".max" || extension == ".stl") {
        return CoordinateSystem::RightHanded;
    }

    YA_CORE_WARN("Unknown handedness for model format '{}', assuming engine coordinate system", extension);
    return ENGINE_COORDINATE_SYSTEM;
}

inline std::string resolveImportedAssetPath(std::string_view directory, std::string_view rawPath)
{
    if (rawPath.empty()) {
        return {};
    }

    const auto normalizedRawPath = normalizeImportedPathString(rawPath);
    const std::filesystem::path sourcePath(normalizedRawPath);
    if (sourcePath.is_absolute()) {
        return canonicalizeAssetPath(sourcePath.generic_string());
    }

    if (isMountedAssetPath(normalizedRawPath) || isProjectRelativeAssetPath(normalizedRawPath)) {
        return canonicalizeAssetPath(normalizedRawPath);
    }

    const auto normalizedDirectory = normalizeImportedPathString(directory);
    if (!normalizedDirectory.empty() &&
        (normalizedRawPath == normalizedDirectory || normalizedRawPath.starts_with(normalizedDirectory + "/"))) {
        return canonicalizeAssetPath(normalizedRawPath);
    }

    const auto resolvedPath = (std::filesystem::path(normalizedDirectory) / sourcePath).lexically_normal();
    return canonicalizeAssetPath(resolvedPath.generic_string());
}

inline void setTextureAlias(MaterialData& matData, const FName& primary, const FName& alias, const std::string& path)
{
    if (path.empty()) {
        return;
    }

    const auto resolvedPath = resolveImportedAssetPath(matData.directory, path);
    if (resolvedPath.empty()) {
        return;
    }

    matData.setTexturePath(primary, resolvedPath);
    matData.setTexturePath(alias, resolvedPath);
}

} // namespace ya::model_importer::detail
