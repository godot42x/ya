#pragma once

#include "Core/Api.h"
#include "Resource/Core/Meta/AssetImporter.h"
#include "Resource/Import/ModelImportSettings.h"

#include <string>

namespace ya
{

/// Offline importer for the non-glTF source model formats (.obj/.fbx/.dae and
/// whatever else Assimp reads). It produces the same product contract as the
/// glTF importer: glb-v1 geometry, material-v1, prefab-v1 and (for embedded
/// images) image-v1. It deliberately produces no legacy import-model data; the
/// product shapes are the asset contract, not a runtime mesh.
class YA_RESOURCE_IMPORT_API AssimpAssetImporter final : public IAssetImporter
{
  public:
    [[nodiscard]] std::string_view typeName() const override;
    [[nodiscard]] uint32_t         version() const override;
    [[nodiscard]] type_index_t     settingsType() const override;
    bool import(FAssetImportContext& context, std::string& error) const override;
};

/// Registers the importer (and its reflected settings) with the asset importer
/// registry. Tools call this once during startup.
YA_RESOURCE_IMPORT_API void registerAssimpAssetImporter();

} // namespace ya
