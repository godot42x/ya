#pragma once

#include "Core/Api.h"
#include "Core/Common/AssetId.h"
#include "Resource/Core/Meta/AssetMeta.h"

struct VirtualFileSystem;

#include <cstddef>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace ya
{

struct AssetTypeDesc;

// Diagnostic emitted by a content-root scan. Every case means the involved
// UUID must not be resolved; the registry never picks one of two candidates.
enum class EAssetDiagnosticCode
{
    DuplicateUuid,        // two files declare the same uuid
    InvalidSidecar,       // sidecar unreadable or fails the owner schema (incl. no uuid)
    SidecarWithoutSource, // sidecar exists but its source file is gone
    UpstreamChanged,      // external override's basedOn no longer matches the upstream sidecar
    ConflictingExternalUuid, // external override names a different uuid than its upstream sidecar
    InvalidNativeDocument, // native document head unreadable, wrong type/version, or missing uuid
    InvalidAssetPath       // path segment is not portable (":", "*", "?", quotes, trailing space/dot, ...)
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
    std::string sidecarPath; // source-side or Project://.ya-meta sidecar
    bool        hasSidecar = false;
    bool        hasSource  = false;
    bool        bExternalMeta = false;
    std::string packagedFormat; // package manifest format for an in-package payload
    uint32_t    packagedEntry = 0;
    AssetId     ownerUuid{}; // source asset that owns this subasset; nil for top-level assets
    std::string subassetLabel; // "Mesh/Body", "Material/Skin", "Prefab", ...
    AssetMeta   meta; // effective metadata after external overrides are merged
};

// Content-root catalog: uuid -> record and path -> uuid. Scanning reads sidecars
// (source assets) and native document heads (documents carry their own uuid); it
// never writes files (the editor/tooling creates a sidecar for a source that
// lacks one, the runtime does not).
class YA_RESOURCE_CORE_API AssetRegistry
{
  public:
    void clear();

    // Recursively scans every root for `<source>.ya-meta.json` sidecars and
    // rebuilds both tables from scratch. Returns false only when a root cannot
    // be traversed; per-asset problems become diagnostics, not a false return.
    bool scanRoots(const std::vector<std::string>& roots);

    // Scans the content roots and <projectRoot>/.ya-meta external metadata tree
    // through the caller's mount table. This is the single scan entry shared by
    // the runtime resolver and the command-line tooling.
    bool scanProject(const ::VirtualFileSystem& vfs);

    // Packaged runtime: build the registry only from Assets/manifest.json. No
    // directory is scanned; entry.file is resolved under packageRoot and the
    // entry.path spelling is installed as the path->uuid lookup the scripts use.
    // Returns false with `error` on a malformed manifest or a missing file.
    bool loadFromManifest(const std::string& manifestPath, const std::string& packageRoot, std::string& error);

    [[nodiscard]] bool isPackaged() const { return _bPackaged; }

    // Tooling/editor only: give a source file with no sidecar a fresh uuid and
    // write the sidecar, then register it. The runtime never calls this (it does
    // not write files). Returns false with \`error\` when the source extension has
    // no registered asset type.
    bool ensureSidecarFor(const std::string& sourcePath, std::string& error);

    [[nodiscard]] const AssetRecord* findByUuid(const AssetId& uuid) const;
    [[nodiscard]] const AssetRecord* findByPath(const std::string& path) const;
    [[nodiscard]] std::optional<AssetId>     uuidForPath(const std::string& path) const;

    /// The result of reading a declared spelling. A spelling names its mount
    /// (`Project:Textures/x.png`); `Mount:/tail` and a missing mount are reported,
    /// never repaired or guessed.
    struct FDeclaredSpelling
    {
        std::optional<AssetId> uuid;              // the asset, when the spelling names one
        std::string            canonicalSpelling;  // the deepest mount's spelling of it
        std::string            physicalPath;       // translated disk path, when the mount has one
        std::string            correctedSpelling; // the readable form, for a malformed one
        bool                   bMissingMount = false;
    };

    /// The mount table the spellings translate through: the VFS the caller
    /// registered. Without one a spelling is unreadable, not a path guess.
    void setMountTable(const ::VirtualFileSystem* mountTable);

    /// Resolve the spelling a document used: the VFS mount table turns
    /// `Project:Textures/x.png` into a file, and this registry owns the identity
    /// that file declares. Unknown mounts and paths outside every root are no
    /// answer, not a guess.
    [[nodiscard]] FDeclaredSpelling resolveDeclaredSpelling(const std::string& spelling) const;

    // The canonical spelling of a file the scan walks by disk path: the deepest
    // mount that contains it. Owners that are not assets are stored this way, so a
    // document has one node key however the caller named it.
    [[nodiscard]] std::string canonicalSpellingForPath(const std::string& path) const;
    [[nodiscard]] std::optional<std::string> pathForUuid(const AssetId& uuid) const;

    [[nodiscard]] const std::vector<AssetRecord>&     records() const { return _records; }
    [[nodiscard]] const std::vector<AssetDiagnostic>& diagnostics() const { return _diagnostics; }
    [[nodiscard]] size_t recordCount() const { return _records.size(); }
    [[nodiscard]] size_t diagnosticCount() const { return _diagnostics.size(); }

  private:
    void addDiagnostic(EAssetDiagnosticCode code, std::string message, const AssetId& uuid, std::string path);
    void registerSubassets(const AssetRecord& parent);
    bool ingestSidecar(const std::string& sidecarPath, const std::string& sourcePath, bool bExternal = false);
    bool ingestExternalSidecar(const std::string& sidecarPath, const std::string& sourcePath,
                               const ::VirtualFileSystem& vfs);
    bool ingestDocument(const std::string& documentPath, const AssetTypeDesc& type);
    void appendBuiltinMeshes();
    std::optional<std::string> externalMetaPathFor(const std::string& sourcePath, std::string& error) const;

    std::vector<AssetRecord>                _records;
    std::unordered_map<AssetId, size_t>     _uuidToIndex;
    std::unordered_map<std::string, size_t> _pathToIndex;
    std::vector<AssetDiagnostic>            _diagnostics;
    // Roots of the last scan: a translated spelling is keyed the way the scan
    // keyed the file (absolute or root-relative, whichever the caller passed).
    std::vector<std::string>                _roots;
    const ::VirtualFileSystem*              _mountTable = nullptr;
    bool                                    _bPackaged  = false;
};

// Normalizes a path for table keys (lexically, no filesystem access).
YA_RESOURCE_CORE_API std::string normalizeAssetPathKey(const std::string& path);

} // namespace ya
