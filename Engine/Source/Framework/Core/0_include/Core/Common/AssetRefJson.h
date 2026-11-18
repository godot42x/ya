#pragma once

// Asset references are reflected value types with a wire form of their own:
// {uuid, hint}, or {} for an empty ref. The codec lives here, in the asset
// layer, and is registered into the reflection TypeRegistry as an FJsonFacet;
// ReflectionSerializer never learns what an asset is.
//
// hint is display/repair context only. Resolution always goes through the
// AssetId and the installed resolver.

#include "Core/Api.h"
#include "Core/Common/AssetId.h"
#include "Core/TypeIndex.h"

#include <nlohmann/json.hpp>

#include <string>

namespace ya
{

struct AssetRefBase;

YA_CORE_API nlohmann::json serializeAssetRefJson(const AssetRefBase& ref);
YA_CORE_API void               deserializeAssetRefJson(AssetRefBase& ref, const nlohmann::json& json);

/// Reads the identity out of a reference wire form without instantiating a live
/// ref: no resolver lookup, no bind, no asset load. That is what an offline
/// reader (the dependency scan) needs: the identity and nothing else. An empty
/// object is the empty reference and succeeds with a nil id. A missing uuid, an
/// unknown key, a non-string value or an unparsable uuid is an error, so the old
/// path-only form fails here exactly as it fails at load time.
[[nodiscard]] YA_CORE_API bool readAssetRefIdentity(const nlohmann::json& json, AssetId& out, std::string& hint,
                                                    std::string& error);

/// Attach the asset-ref JSON codec to a reflected ref type. The caller owns
/// making sure the type's reflection is registered (RefT::__ensure_reflection_registered).
YA_CORE_API void registerAssetRefJsonFacet(type_index_t refType);

/// Immediate form, for the class-driven collector which runs after the deferred
/// class registrations have completed.
YA_CORE_API void registerAssetRefJsonFacetNow(type_index_t refType);

} // namespace ya
