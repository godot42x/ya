#pragma once

#include "Core/Api.h"
#include "Core/Common/AssetId.h"
#include "Core/Math/Geometry.h"

#include <array>
#include <string_view>

namespace ya
{

/// The six built-in primitive meshes are engine assets with no file. Their
/// identities are fixed here so scene data, editor creation menus and content
/// migration agree on the same uuid; the runtime maps each back to
/// PrimitiveMeshCache instead of opening a file.
struct YA_RESOURCE_CORE_API FBuiltinMeshAsset
{
    std::string_view   name;
    std::string_view   uuid;
    EPrimitiveGeometry geometry = EPrimitiveGeometry::None;
};

inline constexpr std::array<FBuiltinMeshAsset, 6> kBuiltinMeshAssets{{
    {"Cube", "551b4010-1b12-415f-9ed1-7aef3a15b1d1", EPrimitiveGeometry::Cube},
    {"Sphere", "0f9c609e-48c5-4f9f-96ee-3a71ce258f76", EPrimitiveGeometry::Sphere},
    {"Plane", "1ee67e79-7aea-4d8a-ad68-d5c31e87b184", EPrimitiveGeometry::Plane},
    {"Cylinder", "a6b7e04c-86ea-4941-a1a3-c95554a43884", EPrimitiveGeometry::Cylinder},
    {"Cone", "35cf64fb-4bab-45a7-aa65-cadf8dd2acd4", EPrimitiveGeometry::Cone},
    {"Quad", "4d1b67f6-ed3c-4fc9-8aea-4d180771bf87", EPrimitiveGeometry::Quad},
}};

/// The built-in geometry an id names, or None for an ordinary asset id.
[[nodiscard]] YA_RESOURCE_CORE_API EPrimitiveGeometry builtinMeshGeometry(const AssetId& uuid);

/// Canonical readable hint for one built-in, e.g. "Builtin://Mesh/Cube".
[[nodiscard]] YA_RESOURCE_CORE_API std::string builtinMeshHint(EPrimitiveGeometry geometry);

/// The six built-in ids as AssetId values. Parsing is done once; these are the
/// same identities the constants above publish.
[[nodiscard]] YA_RESOURCE_CORE_API const std::array<AssetId, 6>& builtinMeshIds();

} // namespace ya
