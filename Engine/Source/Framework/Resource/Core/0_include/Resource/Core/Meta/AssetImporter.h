#pragma once

#include "Core/Api.h"
#include "Core/TypeIndex.h"
#include "Resource/Core/Meta/AssetRegistry.h"
#include "Resource/Core/Meta/DerivedCache.h"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace ya
{

struct AssetRecord;

/// Work area handed to an importer. The importer records every input it read,
/// registers products, and may write generation-local files into stagingDir.
struct YA_RESOURCE_CORE_API FAssetImportContext
{
    const AssetRecord&   asset;
    std::filesystem::path stagingDir;
    std::string           sourceSpelling;
    nlohmann::json        settings;
    /// The scan the import belongs to, when the caller has one. Importers use it
    /// to resolve an external texture identity through the registry (which owns
    /// the Engine ThirdParty .ya-meta overrides) instead of guessing.
    const AssetRegistry*  registry = nullptr;
    nlohmann::json        externalUris = nlohmann::json::object();
    std::vector<FDerivedInput> inputs;
    std::map<std::string, FDerivedProduct> products;

    // Sidecar bookkeeping owned by this import. The service commits these
    // maps back to the sidecar after the importer succeeds.
    std::map<std::string, AssetId>              subassets;
    std::map<std::string, AssetId>              retired;
    std::map<std::string, AssetMeta::RemapTarget> remap;
    std::set<std::string>                       claimedLabels;

    FAssetImportContext(const AssetRecord& record, std::filesystem::path staging, std::string spelling,
                        const AssetRegistry* registry = nullptr)
        : asset(record)
        , stagingDir(std::move(staging))
        , sourceSpelling(std::move(spelling))
        , settings(record.meta.settings)
        , registry(registry)
        , subassets(record.meta.subassets)
        , retired(record.meta.retired)
        , remap(record.meta.remap)
    {
    }

    /// Reuses the sidecar UUID for an existing label and allocates a fresh one
    /// for a new label. Retired UUIDs are never reused.
    AssetId claimSubasset(const std::string& label);

    /// The material UUID written into prefab slots. The imported material
    /// subasset keeps its own UUID even when a remap replaces it.
    AssetId effectiveMaterialUuid(const std::string& materialLabel);

    bool addInput(const std::filesystem::path& file, std::string spelling, std::string& error);
    bool addProduct(const AssetId& productUuid, FDerivedProduct product, std::string& error);
    [[nodiscard]] std::filesystem::path productPath(std::string_view relative) const;
    bool writeProduct(std::string_view relative, std::string_view bytes, std::string& error) const;
};

class YA_RESOURCE_CORE_API IAssetImporter
{
  public:
    virtual ~IAssetImporter() = default;

    [[nodiscard]] virtual std::string_view typeName() const = 0;
    [[nodiscard]] virtual uint32_t         version() const  = 0;
    /// Reflected settings type, or 0 when the importer takes no settings.
    /// The import service fills defaults and rejects unknown keys through this
    /// one schema instead of each importer carrying its own JSON field table.
    [[nodiscard]] virtual type_index_t     settingsType() const { return 0; }
    virtual bool import(FAssetImportContext& context, std::string& error) const = 0;
};

class YA_RESOURCE_CORE_API AssetImporterRegistry
{
  public:
    static AssetImporterRegistry& get();

    void registerImporter(std::unique_ptr<IAssetImporter> importer);
    [[nodiscard]] const IAssetImporter* find(std::string_view type) const;

  private:
    mutable std::mutex                            _mutex;
    std::vector<std::unique_ptr<IAssetImporter>> _importers;
};

} // namespace ya
