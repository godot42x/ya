#pragma once

#include "Core/Api.h"
#include "Resource/Core/Meta/AssetImporter.h"
#include "Resource/Core/Meta/DerivedCache.h"

#include <string>

namespace ya
{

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
