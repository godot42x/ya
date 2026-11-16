#pragma once

#include "Core/Api.h"
#include "Core/Reflection/Reflection.h"
#include "Resource/Core/Meta/AssetImporter.h"

#include <string>

namespace ya
{

/// Import settings for the native glTF/GLB source importer.
struct FModelImportSettings
{
    YA_REFLECT_BEGIN(FModelImportSettings)
    YA_REFLECT_FIELD(materialFamily)
    YA_REFLECT_FIELD(flipTextureV)
    YA_REFLECT_END()

    std::string materialFamily = "pbr";
    bool        flipTextureV   = false;
};

/// Imports .gltf/.glb into glb-v1, image-v1, material-v1 and prefab-v1.
/// It deliberately does not reuse the legacy ModelComponent importer: the
/// product shapes are the asset contract, not ImportedModelData.
class YA_RESOURCE_IMPORT_API GltfAssetImporter final : public IAssetImporter
{
  public:
    [[nodiscard]] std::string_view typeName() const override;
    [[nodiscard]] uint32_t         version() const override;
    [[nodiscard]] type_index_t     settingsType() const override;
    bool import(FAssetImportContext& context, std::string& error) const override;
};

/// Registers the importer (and its reflected settings) with the asset importer
/// registry. Tools call this once during startup.
YA_RESOURCE_IMPORT_API void registerGltfAssetImporter();

} // namespace ya
