#pragma once

#include "Core/Common/AssetRef.h"

namespace ya
{

/// The source model formats the offline importers read. These files are import
/// input, not runtime assets: the bytes a build ships are the cooked products
/// (glb-v1 geometry, material-v1, prefab-v1) that the importers write.
///
/// This ref carries no resource slot and no importer is keyed by its name -- the
/// importers answer to "gltf" and "model" -- so it exists for the two readers that
/// need the formats named: the content browser, and the packer, which must refuse
/// a source model in a package closure by name instead of treating a readable
/// suffix as a complete asset. See EAssetPacking::NeedsProducer.
struct YA_RESOURCE_IMPORT_API ModelSourceAssetRef : public AssetRefBase
{
    YA_REFLECT_BEGIN(ModelSourceAssetRef, AssetRefBase)
    YA_REFLECT_END()
    YA_REFLECT_COPIES_AS_VALUE()

    /// Nothing to bind: an import source is never loaded as an asset.
    void rebind() override {}

    [[nodiscard]] AssetTypeDesc assetTypeDesc() const override
    {
        return AssetTypeDesc{
            .name        = "ModelSource",
            .displayName = "Select Source Model",
            // Every format the two importers accept, plus the companions they
            // read alongside (.mtl for OBJ, .bin for glTF buffers). A companion
            // cannot be a leaf either, so it gets the same answer.
            .extensions = {".gltf", ".glb", ".obj", ".fbx", ".dae", ".mtl", ".bin"},
            .packing    = EAssetPacking::NeedsProducer,
            .refType    = type_index_v<ModelSourceAssetRef>,
        };
    }
};

} // namespace ya
