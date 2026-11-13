#pragma once

#include "Core/Api.h"
#include "Core/Common/AssetId.h"

#include <cstddef>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace ya
{

// Diagnostic emitted by a content-root scan. Every case means the involved
// UUID must not be resolved; the registry never picks one of two candidates.
enum class EAssetDiagnosticCode
{
    DuplicateUuid,       // two files declare the same uuid
    InvalidSidecar,      // sidecar unreadable or fails the owner schema (incl. no uuid)
    SidecarWithoutSource // sidecar exists but its source file is gone
};

struct AssetDiagnostic
{
    EAssetDiagnosticCode code;
    std::string          message;
    AssetId              uuid; // nil when the sidecar never yielded one
    std::string          path; // sidecar or source path involved
};

// One source asset discovered by a scan. Builtins (no file) carry an empty
// sourcePath; the runtime path is only a hint, identity is the uuid.
struct AssetRecord
{
    AssetId     uuid;
    std::string type;
    std::string sourcePath; // lexically-normalized; empty for builtins
    bool        hasSidecar = false;
    bool        hasSource  = false;
};

// Content-root catalog: uuid -> record and path -> uuid. Scanning reads only
// sidecars; it never writes files (the editor/tooling creates a sidecar for a
// source that lacks one, the runtime does not).
class YA_RESOURCE_CORE_API AssetRegistry
{
  public:
    void clear();

    // Recursively scans every root for `<source>.ya-meta.json` sidecars and
    // rebuilds both tables from scratch. Returns false only when a root cannot
    // be traversed; per-asset problems become diagnostics, not a false return.
    bool scanRoots(const std::vector<std::string>& roots);

    [[nodiscard]] const AssetRecord* findByUuid(const AssetId& uuid) const;
    [[nodiscard]] const AssetRecord* findByPath(const std::string& path) const;
    [[nodiscard]] std::optional<AssetId>     uuidForPath(const std::string& path) const;
    [[nodiscard]] std::optional<std::string> pathForUuid(const AssetId& uuid) const;

    [[nodiscard]] const std::vector<AssetRecord>&     records() const { return _records; }
    [[nodiscard]] const std::vector<AssetDiagnostic>& diagnostics() const { return _diagnostics; }
    [[nodiscard]] size_t recordCount() const { return _records.size(); }
    [[nodiscard]] size_t diagnosticCount() const { return _diagnostics.size(); }

  private:
    void addDiagnostic(EAssetDiagnosticCode code, std::string message, const AssetId& uuid, std::string path);
    bool ingestSidecar(const std::string& sidecarPath, const std::string& sourcePath);

    std::vector<AssetRecord>                _records;
    std::unordered_map<AssetId, size_t>     _uuidToIndex;
    std::unordered_map<std::string, size_t> _pathToIndex;
    std::vector<AssetDiagnostic>            _diagnostics;
};

// Normalizes a path for table keys (lexically, no filesystem access).
YA_RESOURCE_CORE_API std::string normalizeAssetPathKey(const std::string& path);

} // namespace ya
