#pragma once

#include "Core/Common/AssetRef.h"

namespace ya
{

/// The scene document type SceneSerializer reads and writes. A scene has no
/// resource slot -- the editor loads it through its own scene lifecycle -- so this
/// ref carries only the registry row: the extension a picker filters on and the
/// type the editor's opener table keys by.
struct YA_SCENE_SERIALIZATION_API SceneAssetRef : public AssetRefBase
{
    YA_REFLECT_BEGIN(SceneAssetRef, AssetRefBase)
    YA_REFLECT_END()
    YA_REFLECT_COPIES_AS_VALUE()

    /// Nothing to bind: a scene is loaded by the scene lifecycle, not by an asset
    /// slot. Required by the base class, and a no-op on purpose.
    void rebind() override {}

    [[nodiscard]] AssetTypeDesc assetTypeDesc() const override
    {
        return AssetTypeDesc{
            .name        = "Scene",
            .displayName = "Select Scene",
            .extensions  = {".scene.json"},
            // Authored document: the scene dependency producer proves which
            // entities and assets it names.
            .packing     = EAssetPacking::Shippable,
            .refType     = type_index_v<SceneAssetRef>,
        };
    }
};

} // namespace ya
