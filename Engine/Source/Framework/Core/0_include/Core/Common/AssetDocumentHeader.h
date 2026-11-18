#pragma once

#include "Core/Api.h"
#include "Core/Common/AssetId.h"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <string>
#include <string_view>

namespace ya
{

// The document head every native asset carries (material, scene, prefab, and
// any other JSON document type a ref can point at). Identity lives in the file
// itself, never in a sidecar: a document without these fields is not an asset.
struct AssetDocumentHeader
{
    std::string type;
    uint32_t    version = 0;
    AssetId     uuid;
};

// Strictly parses one native document (duplicate keys rejected) and validates
// the head against the caller's expected schema. On success outDocument holds
// the whole parsed document (head included) and out the head.
[[nodiscard]] YA_CORE_API bool parseAssetDocumentHeader(std::string_view text, std::string_view expectedType,
                                                        uint32_t expectedVersion, nlohmann::json& outDocument,
                                                        AssetDocumentHeader& out, std::string& error);

// Writes the head onto an already-built document object.
YA_CORE_API void applyAssetDocumentHeader(nlohmann::json& document, std::string_view type, uint32_t version,
                                          const AssetId& uuid);

} // namespace ya
