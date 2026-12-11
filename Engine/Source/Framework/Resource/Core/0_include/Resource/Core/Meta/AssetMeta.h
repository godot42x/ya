#pragma once

#include "Core/Api.h"
#include "Core/Common/AssetId.h"

#include <nlohmann/json.hpp>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace ya
{

/// Sidecar metadata for any asset file, stored next to the source as
/// `<asset-path>.ya-meta.json`.
///
/// The sidecar is the asset's identity and owner record: a stable 128-bit
/// `uuid`, a schema `version`, an opaque `settings` object interpreted by the
/// asset's importer, and the subasset / retired / remap bookkeeping used by the
/// derived cache. It never stores the asset's own path -- the path is the lookup
/// key, not part of identity.
struct AssetMeta
{
    static constexpr uint32_t kSchemaVersion = 1;

    /// A remap target is an external asset that replaces an imported
    /// subasset. v1 only allows Material/<Name> labels to be remapped.
    struct RemapTarget
    {
        AssetId     uuid;
        std::string hint;

        bool operator==(const RemapTarget& other) const { return uuid == other.uuid && hint == other.hint; }
    };

    std::string                  type;
    uint32_t                     version = kSchemaVersion;
    AssetId                      uuid;
    nlohmann::json               settings = nlohmann::json::object();
    std::map<std::string, AssetId>                 subassets;
    std::map<std::string, AssetId>                 retired;
    std::map<std::string, RemapTarget>             remap;

    // External override sidecars (Project://.ya-meta/<Mount>/...) name the
    // upstream sidecar they extend instead of duplicating its settings. The
    // override fields are empty for ordinary source-side sidecars.
    bool                         bOverride = false;
    std::string                  basedOn;
    nlohmann::json               overrides = nlohmann::json::object();

    /// Stable hash of `settings` for a composite cache key.
    YA_RESOURCE_CORE_API size_t settingsHash() const;

    /// Deterministic content hash used by `basedOn`: FNV-1a 64-bit over the
    /// canonical sidecar JSON, printed as 16 lowercase hex characters.
    [[nodiscard]] YA_RESOURCE_CORE_API static std::string stableHash(const AssetMeta& meta);

    // ── Strict codec ──────────────────────────────────────────────────────

    /// Parses the sidecar text (rejecting duplicate JSON keys) and validates
    /// the owner schema. On failure `out` is left untouched and `error` says why.
    [[nodiscard]] static YA_RESOURCE_CORE_API bool parse(std::string_view text, AssetMeta& out, std::string& error);

    /// Validates an already-parsed document against the owner schema.
    [[nodiscard]] static YA_RESOURCE_CORE_API bool decode(const nlohmann::json& document, AssetMeta& out,
                                                          std::string& error);

    [[nodiscard]] YA_RESOURCE_CORE_API nlohmann::json toJson() const;

    // ── Disk I/O ──────────────────────────────────────────────────────────

    /// Parse a sidecar from TEXT. The caller supplies the bytes, because the one door for
    /// reading a sidecar at runtime is the VFS namespace: a sidecar is an asset like any
    /// other ("<asset>.ya-meta.json"). `origin` names the file in diagnostics only.
    static YA_RESOURCE_CORE_API AssetMeta fromText(std::string_view text, std::string_view origin);

    /// Loads and validates the sidecar from a HOST path; authoring/tests only. Runtime
    /// readers must go through the VFS (`fromText` with the bytes it read). Returns a
    /// default-constructed meta on a missing or invalid file (logged).
    static YA_RESOURCE_CORE_API AssetMeta loadFromFile(const std::string& metaPath);

    /// Writes the sidecar atomically (temp + read-back + rename). Logs on failure.
    YA_RESOURCE_CORE_API void saveToFile(const std::string& metaPath) const;

    // ── Path helpers ──────────────────────────────────────────────────────

    static YA_RESOURCE_CORE_API std::string metaPathFor(const std::string& assetPath);
    static YA_RESOURCE_CORE_API bool        metaFileExists(const std::string& assetPath);

    // ── Comparison ────────────────────────────────────────────────────────

    YA_RESOURCE_CORE_API bool operator==(const AssetMeta& other) const;
    bool                     operator!=(const AssetMeta& other) const { return !(*this == other); }
};

} // namespace ya
