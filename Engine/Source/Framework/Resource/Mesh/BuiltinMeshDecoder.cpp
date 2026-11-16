#include "Resource/Core/Mesh/BuiltinMeshAssets.h"

#include "Core/Common/AssetSlot.h"
#include "Resource/Core/Meta/AssetDecoder.h"
#include "Resource/Mesh/PrimitiveMeshCache.h"

#include <memory>

namespace ya
{

namespace
{

AssetSlotHandle decodeBuiltinMesh(const FAssetDecodeRequest& request)
{
    if (request.record == nullptr) {
        return {};
    }
    const EPrimitiveGeometry geometry = builtinMeshGeometry(request.record->uuid);
    if (geometry == EPrimitiveGeometry::None) {
        return {};
    }
    std::shared_ptr<Mesh> mesh = PrimitiveMeshCache::get().getMeshShared(geometry);
    if (!mesh) {
        return {};
    }
    auto slot = std::make_shared<AssetSlot<Mesh>>();
    slot->resource   = std::move(mesh);
    slot->state      = EAssetSlotState::Ready;
    slot->generation = 1;
    return slot;
}

struct BuiltinMeshDecoderRegistration
{
    BuiltinMeshDecoderRegistration()
    {
        AssetDecoderRegistry::get().registerFormatDecoder("builtin", &decodeBuiltinMesh);
    }
};

const BuiltinMeshDecoderRegistration g_builtinMeshDecoderRegistration;

} // namespace

} // namespace ya
