#pragma once

#include "Core/Common/AssetRef.h"

namespace ya
{

struct Mesh;

/// Standard asset-ref slot for a mesh. Holds only AssetId + hint, exactly like
/// TextureRef/ModelRef; the slot is filled by the "builtin" (P4) or future
/// "glb-v1" (P6) decoder. The readable hint is mandatory on save:
/// "Builtin://Mesh/Cube" for the six engine primitives.
struct YA_RESOURCE_CORE_API MeshAssetRef : public AssetRef<Mesh>
{
    YA_REFLECT_BEGIN(MeshAssetRef, AssetRefBase)
    YA_REFLECT_END()
    YA_REFLECT_COPIES_AS_VALUE()

    MeshAssetRef() = default;
    explicit MeshAssetRef(const std::string& path) : AssetRef<Mesh>(path) { rebind(); }

    [[nodiscard]] AssetTypeDesc assetTypeDesc() const override
    {
        return AssetTypeDesc{
            .name         = "Mesh",
            .displayName  = "Select Mesh",
            .extensions   = {},
            .refType      = type_index_v<MeshAssetRef>,
            .resourceType = type_index_v<Mesh>,
        };
    }
};

} // namespace ya
