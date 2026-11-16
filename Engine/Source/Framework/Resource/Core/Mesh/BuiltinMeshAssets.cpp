#include "Resource/Core/Mesh/BuiltinMeshAssets.h"

#include "Core/Log.h"

namespace ya
{

namespace
{

std::array<AssetId, 6> makeBuiltinMeshIds()
{
    std::array<AssetId, 6> ids{};
    for (std::size_t index = 0; index < kBuiltinMeshAssets.size(); ++index) {
        std::string error;
        if (!AssetId::parse(kBuiltinMeshAssets[index].uuid, ids[index], error)) {
            YA_CORE_ERROR("builtin mesh {} has an invalid uuid: {}", kBuiltinMeshAssets[index].name, error);
        }
    }
    return ids;
}

} // namespace

const std::array<AssetId, 6>& builtinMeshIds()
{
    static const std::array<AssetId, 6> ids = makeBuiltinMeshIds();
    return ids;
}

std::string builtinMeshHint(EPrimitiveGeometry geometry)
{
    for (const FBuiltinMeshAsset& asset : kBuiltinMeshAssets) {
        if (asset.geometry == geometry) {
            return "Builtin://Mesh/" + std::string(asset.name);
        }
    }
    return {};
}

EPrimitiveGeometry builtinMeshGeometry(const AssetId& uuid)
{
    const auto& ids = builtinMeshIds();
    for (std::size_t index = 0; index < ids.size(); ++index) {
        if (ids[index] == uuid) {
            return kBuiltinMeshAssets[index].geometry;
        }
    }
    return EPrimitiveGeometry::None;
}

} // namespace ya
