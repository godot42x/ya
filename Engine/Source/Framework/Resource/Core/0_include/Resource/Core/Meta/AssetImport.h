#pragma once

#include "Core/Api.h"
#include "Resource/Core/Meta/AssetImporter.h"
#include "Resource/Core/Meta/DerivedCache.h"

#include <string>

namespace ya
{

/// Validate and normalize importer settings through the importer's reflected
/// settings type. Shared by import and by the settings write path so both
/// reject the same unknown fields and type mismatches.
YA_RESOURCE_CORE_API bool normalizeImportSettings(type_index_t type, nlohmann::json& settings,
                                                  std::string& error);

struct FAssetImportResult
{
    bool        bImported  = false;
    bool        bUpToDate  = false;
    bool        bSkipped   = false;
    std::string buildKey;
    std::string generation;
    std::string error;
};

class YA_RESOURCE_CORE_API AssetImportService
{
  public:
    [[nodiscard]] static FAssetImportResult importAsset(const AssetRecord&    record,
                                                       std::string            sourceSpelling,
                                                       const DerivedCache&    cache,
                                                       bool                   force,
                                                       const AssetRegistry*   registry = nullptr);
};

} // namespace ya
