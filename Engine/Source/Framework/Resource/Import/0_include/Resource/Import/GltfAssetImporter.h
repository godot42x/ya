#pragma once

#include "Core/Api.h"
#include "Resource/Core/Meta/AssetImporter.h"
#include "Resource/Import/ModelImportSettings.h"

#include <string>

namespace ya
{

/// Imports .gltf/.glb into glb-v1, image-v1, material-v1 and prefab-v1.
/// It deliberately does not reuse the legacy path-based model loader: the
/// product shapes are the asset contract; there is no legacy import-model path.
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
