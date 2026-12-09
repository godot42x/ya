#pragma once

// The read-only asset operations the editor (P8) and ./ya asset both call:
// check and where. One implementation, because the interesting part is how
// identity and the dependency graph meet the disk; a second answer would drift.
//
// Rules this object owns:
//  - a declaration is spelled the way documents spell it (mount relative); the
//    content root turns it into a file. No project-relative or absolute third
//    spelling is invented here.
//  - reads never write and never lock; writes are a separate operation with
//    their own authority and validation.

#include "Core/Api.h"
#include "Core/Common/AssetId.h"
#include "Resource/Core/Meta/AssetIndex.h" // AssetNodeKey, for describeNodeKey only

#include <nlohmann/json.hpp>

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace ya
{

/// Errors are the cases contract 6.1 says make a uuid unresolvable; everything
/// else the scan cannot prove is a warning, because a tool that calls everything
/// a failure stops being read.
enum class EAssetFindingSeverity : uint8_t
{
    Warning,
    Error,
};

struct FAssetFinding
{
    EAssetFindingSeverity severity = EAssetFindingSeverity::Warning;
    std::string           code;    // stable name: "UnresolvedReference", "DuplicateUuid", ...
    std::string           owner;   // canonical spelling of the involved owner
    std::string           origin;  // where inside the owner; empty for whole-file findings
    std::string           message;
};

// A node as the tool describes it. The key is text, not AssetNodeKey: a report
// is printed, and a reader that needs the graph asks the index.
struct FAssetNodeDescription
{
    std::string nodeKey;     // "asset:<uuid>" / "path:<spelling>"
    std::string label;       // uuid for assets, canonical path otherwise
    std::string assetType;   // registered asset type name; empty when unknown
    std::string sourcePath;  // current disk spelling; empty when the registry has none
    bool        bOwnsEdges = false;
};

struct YA_RESOURCE_CORE_API FAssetCheckReport
{
    std::string                contentRoot;
    /// The scanned roots: the content root plus the engine mounts the runtime
    /// would have (`EngineContent`, `Engine`, as siblings of the content root).
    std::vector<std::string>   roots;

    std::size_t                assetCount = 0;       // project + engine
    std::size_t                projectAssetCount = 0; // under the Content mount
    std::size_t                engineAssetCount  = 0; // under the Engine mount
    std::size_t                edgeCount  = 0;
    std::size_t                declarationCount = 0; // before duplicate collapse
    std::size_t                sceneScriptDeclarations = 0;
    std::size_t                sceneScriptEdges = 0;
    // The same edges grouped by the producer that declared them and by the
    // content root they were scanned from: a total without these is not
    // inspectable, and "which format regressed" is the first question asked.
    std::map<std::string, std::size_t>              edgesByProducer;
    std::vector<std::pair<std::string, std::size_t>> edgesByRoot;
    bool                       bScanned   = false;
    std::vector<FAssetFinding> findings;

    [[nodiscard]] std::size_t  errorCount() const;
    [[nodiscard]] std::size_t  warningCount() const;
};

struct FAssetWriteReport
{
    std::string                        sourceSpelling;
    std::string                        targetSpelling;
    std::string                        sourcePath;
    std::string                        targetPath;
    std::string                        contentRoot;
    bool                               bDryRun           = false;
    bool                               bApplied          = false;
    bool                               bRefused          = false;
    bool                               bContentRootInUse = false;
    std::string                        refusal;
    std::size_t                        sourceAssetCount = 0;
    std::vector<std::string>           steps;
    std::vector<FAssetNodeDescription> referencers;
    std::vector<FAssetNodeDescription> pathReferencers;
    std::vector<FAssetFinding>         findings;
};

struct FAssetWhereReport
{
    bool                               bFound = false;
    std::vector<FAssetFinding>         findings; // an unreadable query, reported instead of guessed
    FAssetNodeDescription              subject;
    std::vector<FAssetNodeDescription> forward;
    std::vector<FAssetNodeDescription> referencers;
};

struct FAssetImportReport
{
    std::string                contentRoot;
    std::size_t                assetCount = 0;
    std::size_t                imported   = 0;
    std::size_t                upToDate   = 0;
    std::size_t                skipped    = 0;
    std::size_t                failed     = 0;
    std::vector<FAssetFinding> findings;
};

/// The asset's import settings, edited through the importer's reflected
/// settings type. Color space and every other imported property belong here,
/// not to the material slot that references the asset.
struct FAssetSettingsReport
{
    std::string                sourceSpelling;
    std::string                sourcePath;
    std::string                sidecarPath;
    std::string                importer;
    nlohmann::json             settings = nlohmann::json::object();
    bool                       bChanged = false;
    bool                       bExternal = false;
    std::vector<FAssetFinding> findings;
};

// The packer's offline graph: roots are authoring facts, assets/files are the
// exact closure, and diagnostics explain why a uuid or path is not provable.
struct FAssetDepsRoot
{
    std::string path;        // asset node path, empty for an asset root
    std::string sourcePath;  // absolute file path
    std::string workspacePath;
};

struct FAssetDepsAsset
{
    std::string uuid;
    std::string kind;
    std::string format;       // source-v1 | native-v1 | derived product format
    std::string sourcePath;   // authored source, may carry #Label for a child
    std::string productPath;  // concrete file to package (source or Derived)
    std::string canonicalSpelling;
    std::string workspacePath;
    uint32_t    entry = 0;
};

struct FAssetDepsFile
{
    std::string path;
    std::string sourcePath;
    std::string workspacePath;
};

struct YA_RESOURCE_CORE_API FAssetDepsReport
{
    std::string                  projectRoot;
    std::string                  engineRoot;
    std::string                  contentRoot;
    std::size_t                  rootCount = 0;
    std::vector<FAssetDepsRoot>  roots;
    std::vector<FAssetDepsAsset> assets;
    std::vector<FAssetDepsFile>  files;
    std::vector<std::string>     missing;
    std::vector<FAssetFinding>   diagnostics;

    [[nodiscard]] bool hasErrors() const;
};

struct FAssetTypePackingSuffix
{
    std::string suffix;
    std::string packing; // shippable | needs_producer
};

struct FAssetTypePacking
{
    std::string                              name;
    std::vector<FAssetTypePackingSuffix>     suffixes;
};

struct FAssetTypeReport
{
    std::vector<FAssetTypePacking> types;
};

/// One sidecar-recorded sub-resource of a source asset (a mesh, material, or
/// prefab the importer will produce), addressed by the label its sidecar names.
struct FAssetInspectSubasset
{
    std::string label; // e.g. "Mesh/Body", "Material/Skin"
    std::string uuid;  // the asset uuid the sidecar recorded for it
};

/// What a reader can learn about one asset file from its bytes and its sidecar
/// alone -- no importer runs, no DCC opens, nothing is written: what type it is,
/// how many bytes it occupies, the import settings that produced its Derived
/// generation, and the sub-resources the sidecar lists. A type the registry does
/// not know is reported as unknown rather than guessed.
struct YA_RESOURCE_CORE_API FAssetInspectReport
{
    bool                                      bFound = false;
    std::string                               spelling;
    std::string                               sourcePath;  // resolved disk file
    std::string                               sidecarPath; // empty when there is no sidecar
    std::string                               typeName;    // registered asset type name
    std::string                               displayName; // registered type display name
    std::string                               sidecarType; // the type the sidecar records
    std::string                               importer;    // importer that owns the settings
    std::string                               packing;     // shippable | needs_producer
    std::string                               uuid;
    bool                                      bHasSidecar = false;
    bool                                      bExternal   = false;
    uint64_t                                  sizeBytes   = 0;
    std::vector<std::string>                  extensions;
    nlohmann::json                            settings = nlohmann::json::object();
    std::vector<FAssetInspectSubasset>        subassets;
    std::vector<FAssetFinding>                findings;
};

class YA_RESOURCE_CORE_API AssetOperations
{
  public:
    struct FOptions
    {
        /// Content root to scan. Asset declarations are spelled relative
        /// to it: `Content/Textures/x.png` with this set to `<project>/Content`.
        std::string contentRoot;
        /// Project root the Project mount points at; the descriptor supplies it.
        std::string projectRoot;
        /// Canonical `.yaproject` path an instance record names; empty when the
        /// operation is not tied to a project descriptor.
        std::string projectFile;

    /// The engine directory `Engine:` spells; empty takes
    /// `engineRootDirectory()` (the mount table then matches the runtime's).
    std::string engineRoot;
    /// Workspace Derived/ root; empty means DerivedCache::defaultRoot().
    std::string derivedRoot;
    /// Checkout root used to express closure paths relative to the workspace;
    /// empty uses the current directory.
    std::string workspaceRoot;
    /// Project descriptor default scene, relative to the project/content root.
    std::string defaultScene;
    /// Additional explicit closure roots, spelled like a CLI --root value.
    std::vector<std::string> extraRoots;
    };

    explicit AssetOperations(FOptions options);

    [[nodiscard]] const std::string& contentRoot() const { return _options.contentRoot; }

    /// Every contract 6.1 finding for this content root, plus what the scan could
    /// not prove. Reads never take a write lock.
    [[nodiscard]] FAssetCheckReport                check();

    /// Forward edges and referencers of an asset (uuid or path) or a document.
    [[nodiscard]] FAssetWhereReport                where(const std::string& query);

    /// Move/rename an asset and its sidecar as one write. A dry run lists the
    /// refs it would affect; a live instance or another writer blocks bApply.
    [[nodiscard]] FAssetWriteReport move(const std::string& sourceSpelling,
                                         const std::string& targetSpelling,
                                         bool               bApply);

    /// Remove an asset and its sidecar. Refuses when refs exist unless forced.
    [[nodiscard]] FAssetWriteReport remove(const std::string& spelling, bool bForce);

    /// Move the UUID of an old/retired subasset label to a new label in the
    /// source sidecar. No Derived generation is rewritten.
    [[nodiscard]] FAssetWriteReport relink(const std::string& sourceSpelling,
                                           const std::string& oldLabel,
                                           const std::string& newLabel);

    /// Copy a Material/<Name> product out as an independent .ya.material.json
    /// document and record the remap in the source sidecar.
    [[nodiscard]] FAssetWriteReport extract(const std::string& sourceSpelling,
                                            const std::string& label,
                                            const std::string& targetSpelling);

    /// Read the source asset's current import settings. A source with no
    /// sidecar gets a fresh identity first; an unsupported type is a finding.
    [[nodiscard]] FAssetSettingsReport importSettings(const std::string& spelling);

    /// Merge importer-settings fields into the sidecar, validate them through
    /// the importer's reflected settings type, and report the asset dirty. The
    /// caller reimports with importAsset; writing settings does not derive.
    [[nodiscard]] FAssetSettingsReport updateImportSettings(const std::string& spelling,
                                                            const nlohmann::json& overrides);

    /// Import one source asset through its registered importer. A source with
    /// no sidecar gets a fresh identity first; an unsupported type is a finding.
    [[nodiscard]] FAssetImportReport importAsset(const std::string& spelling, bool bForce);

    /// Import every registered importable source asset under this content root.
    /// Assets with no importer (models before P7) are skipped, not failures.
    [[nodiscard]] FAssetImportReport importAll(bool bForce);

    /// Deterministic packer closure: project roots, AssetIndex::closureOf, missing
    /// files and diagnostics. The caller only serializes this report.
    [[nodiscard]] FAssetDepsReport dependencies();

    /// Registered type/suffix packing policy: shippable source/native-v1 versus
    /// NeedsProducer model sources.
    [[nodiscard]] FAssetTypeReport assetTypes();

    /// Explain one asset file from its bytes and sidecar: registered type,
    /// size, import settings and sub-resources. Read-only; never imports and
    /// never opens the file with an importer. A missing file is a named finding.
    [[nodiscard]] FAssetInspectReport inspectAsset(const std::string& spelling);

    /// "asset:<uuid>" / "path:<spelling>": the node key as text.
    [[nodiscard]] static std::string describeNodeKey(const AssetNodeKey& node);

  private:
    FOptions _options;
};

} // namespace ya
