#include "Resource/Core/Meta/AssetDependencyScan.h"

#include "Resource/Core/Meta/DerivedCache.h"

#include "Core/Common/AssetDependencyProducer.h"
#include "Core/Common/AssetRef.h"
#include "Core/Common/AssetTypeRegistry.h"
#include "Core/Os/File.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>

namespace ya
{

namespace
{

bool sameAssetType(std::string_view left, std::string_view right)
{
    if (left.size() != right.size()) {
        return false;
    }
    for (std::size_t i = 0; i < left.size(); ++i) {
        const auto lower = [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); };
        if (lower(static_cast<unsigned char>(left[i])) != lower(static_cast<unsigned char>(right[i]))) {
            return false;
        }
    }
    return true;
}

EAssetDependencyDiagnosticCode toDiagnosticCode(EAssetDeclarationIssue kind)
{
    switch (kind) {
        case EAssetDeclarationIssue::MalformedDocument: {
            return EAssetDependencyDiagnosticCode::MalformedDocument;
        }
        case EAssetDeclarationIssue::UnregisteredSchema: {
            return EAssetDependencyDiagnosticCode::UnregisteredSchema;
        }
        case EAssetDeclarationIssue::UnclassifiedPayload: {
            return EAssetDependencyDiagnosticCode::UnclassifiedPayload;
        }
    }
    return EAssetDependencyDiagnosticCode::MalformedDocument;
}

// One scan run: the registry to ask, the index to write, the report to fill.
class ScanRun
{
  private:
    const AssetRegistry&            _registry;
    AssetIndex&                     _index;
    AssetDependencyReport           _report;
    std::unordered_set<std::string> _scanned;

  public:
    ScanRun(const AssetRegistry& registry, AssetIndex& index)
        : _registry(registry)
        , _index(index)
    {
    }

    void scan(const std::string& path, bool diagnoseMissingProducer)
    {
        scanPath(path, diagnoseMissingProducer, std::nullopt, {});
    }

    /// A Derived product is owned by its product uuid, not by its physical
    /// path: several subassets can share one .glb, but a prefab/material
    /// product document belongs to exactly one child asset.
    void scanDerivedProduct(const AssetId& ownerUuid, const std::string& path, const std::string& format)
    {
        // The product file already carries its real suffix; dispatch by format
        // instead of appending a second, fabricated one.
        const std::string producerSuffix =
            format == "prefab-v1" ? ".prefab.json" : ".ya.material.json";
        scanPath(path, false, AssetNodeKey::ofAsset(ownerUuid), producerSuffix);
    }

  private:
    void scanPath(const std::string& path, bool diagnoseMissingProducer,
                  const std::optional<AssetNodeKey>& ownerOverride,
                  const std::string&                 producerSuffixOverride)
    {
        const std::string  ownerPath = canonicalizeAssetPath(path);
        const std::string  producerSuffix = producerSuffixOverride.empty()
                                                ? assetDependencyProducerSuffix(ownerPath)
                                                : producerSuffixOverride;
        const std::string  producerPath = producerSuffixOverride.empty() || ownerPath.ends_with(producerSuffixOverride)
                                              ? ownerPath
                                              : ownerPath + producerSuffixOverride;
        const AssetNodeKey owner = ownerOverride.has_value() ? *ownerOverride : ownerNode(path);
        if (!_scanned.insert(ownerPath).second) {
            return; // the same referrer nominated twice is still one owner
        }
        _report.owners.push_back(ownerPath);

        std::string               source;
        std::string               readError;
        const Os::EFileReadResult read = Os::readFile(path, source, readError);
        if (read != Os::EFileReadResult::Read) {
            // An unreadable referrer may name anything; the old edges are not
            // evidence of the current file, and leaving no owner entry keeps the
            // node from reading as a reference-free document.
            _index.remove(owner);
            diagnose(EAssetDependencyDiagnosticCode::UnreadableReferrer, ownerPath, {},
                     read == Os::EFileReadResult::Missing ? std::string("file is missing") : readError);
            return;
        }

        // A producer reads a file, so it may fail on content it was never meant to
        // see. Containing that here keeps one broken document from aborting the
        // whole scan.
        std::optional<AssetDependencyProducerResult> produced;
        try {
            produced = produceAssetDependencies(AssetDependencyProducerInput{producerPath, std::move(source)});
        }
        catch (const std::exception& error) {
            _index.remove(owner);
            diagnose(EAssetDependencyDiagnosticCode::ProducerFailed, ownerPath, {},
                     std::string("the producer for this format failed: ") + error.what());
            return;
        }
        if (!produced) {
            _index.remove(owner);
            if (diagnoseMissingProducer) {
                diagnose(EAssetDependencyDiagnosticCode::MissingProducer, ownerPath, {},
                         "no dependency producer is registered for this format, so its references cannot be proven absent");
            }
            return;
        }

        for (const AssetDeclarationIssue& issue : produced->issues) {
            diagnose(toDiagnosticCode(issue.kind), ownerPath, issue.origin, issue.message);
        }

        AssetIndex::Edges edges;
        edges.reserve(produced->edges.size());
        std::unordered_set<AssetId> scriptTargets;
        for (const AssetEdgeDeclaration& declaration : produced->edges) {
            if (producerSuffix == ".scene.json" && declaration.kind == EAssetEdgeKind::Asset &&
                sameAssetType(declaration.expectedType, "LuaScript")) {
                ++_report.sceneScriptDeclarations;
                scriptTargets.insert(declaration.uuid);
            }
            AssetRegistry::FDeclaredSpelling spelled;
            if (declaration.kind == EAssetEdgeKind::Asset) {
                const AssetRecord* record = _registry.findByUuid(declaration.uuid);
                if (record == nullptr) {
                    // The file does say this; dropping the edge would report a broken
                    // reference as "no dependency". Report it and keep it.
                    diagnose(EAssetDependencyDiagnosticCode::UnresolvedReference, ownerPath, declaration.origin,
                             "declared uuid '" + declaration.uuid.toString() + "' is not in the registry");
                }
                else if (!declaration.expectedType.empty() && !sameAssetType(record->type, declaration.expectedType)) {
                    // Contract 6.1: the declaring field is typed (a texture field
                    // naming a mesh is a mistake, not a lesser kind of edge).
                    diagnose(EAssetDependencyDiagnosticCode::KindMismatch, ownerPath, declaration.origin,
                             "field is typed '" + declaration.expectedType + "' but uuid '" +
                                 declaration.uuid.toString() + "' is a '" + record->type + "'");
                }
            }
            else {
                // A spelling must name its mount, and `Mount:/path` sends the reader
                // somewhere else entirely: both are mistakes with one correct form.
                spelled = _registry.resolveDeclaredSpelling(declaration.path);
                if (spelled.bMissingMount) {
                    diagnose(EAssetDependencyDiagnosticCode::MissingMount, ownerPath, declaration.origin,
                             "spelling '" + declaration.path +
                                 "' names no mount; write 'ProjectContent:...' for content, "
                                 "'Project:...' for the rest of the project or 'Engine:...' for engine content");
                }
                else if (!spelled.correctedSpelling.empty()) {
                    diagnose(EAssetDependencyDiagnosticCode::MalformedSpelling, ownerPath, declaration.origin,
                             "spelling '" + declaration.path + "' cannot be read; write '" +
                                 spelled.correctedSpelling + "' (a mount spelling is Mount:path, no slash after the colon)");
                }
                else if (!spelled.uuid.has_value() && !spelled.bMissingMount && !spelled.physicalPath.empty()) {
                    // A path field that names a registered asset format but has no
                    // registry identity is a missing sidecar / document head. This is
                    // exactly how GreedySnake's sprite texture silently disappeared:
                    // the reference was kept as a path node and no one noticed the
                    // texture was never registered. A path-only type (a lua module, a
                    // scene or UI document opened by path) declares neither a store
                    // nor a runtime resource: it owns no identity to be missing, so it
                    // stays a path node without a diagnostic.
                    const std::optional<AssetTypeDesc> type =
                        AssetTypeRegistry::get().findByPath(spelled.physicalPath);
                    if (type && (type->store != nullptr || type->resourceType != 0)) {
                        diagnose(EAssetDependencyDiagnosticCode::UnresolvedReference, ownerPath, declaration.origin,
                                 "path '" + declaration.path +
                                     "' has no identity: no sidecar or document head owns it; create its .ya-meta.json");
                    }
                }
            }
            edges.push_back(targetNode(declaration, spelled));
        }
        const std::size_t declarations = produced->edges.size();
        _index.setDependencies(owner, std::move(edges));
        const std::size_t edgeCount = _index.dependenciesOf(owner).size();
        _report.edgeCount += edgeCount;
        _report.declarationCount += declarations;
        _report.sceneScriptEdges += scriptTargets.size();
        _report.ownerEdges.push_back(AssetDependencyOwnerEdges{
            ownerPath, producerSuffix, edgeCount, declarations});
    }

  public:
    [[nodiscard]] AssetDependencyReport finish()
    {
        std::sort(_report.owners.begin(), _report.owners.end());
        std::sort(_report.ownerEdges.begin(), _report.ownerEdges.end(),
                  [](const AssetDependencyOwnerEdges& left, const AssetDependencyOwnerEdges& right) {
                      if (left.ownerPath != right.ownerPath) {
                          return left.ownerPath < right.ownerPath;
                      }
                      return left.producer < right.producer;
                  });
        return std::move(_report);
    }

  private:
    AssetNodeKey ownerNode(const std::string& path) const
    {
        if (const std::optional<AssetId> uuid = _registry.uuidForPath(path)) {
            return AssetNodeKey::ofAsset(*uuid);
        }
        // A relative nomination is a host path, not a spelling: make it absolute
        // first so the mount table can name the place; without a covering mount
        // keep the caller's spelling (the registry's no-mount fallback).
        std::error_code             ec;
        const std::filesystem::path absolute = std::filesystem::absolute(path, ec).lexically_normal();
        const std::string           hostPath = ec ? path : absolute.string();
        const std::string           canonical = _registry.canonicalSpellingForPath(hostPath);
        if (!canonical.empty() && canonical != hostPath) {
            return AssetNodeKey::ofPath(canonical);
        }
        return AssetNodeKey::ofPath(canonicalizeAssetPath(path));
    }

    // A declared path becomes the asset it names when the registry knows that
    // path, and stays a path node otherwise (lua modules, shaders, fonts, and
    // documents that are not assets yet). Resolution is the registry decision,
    // never the producer's.
    AssetNodeKey targetNode(const AssetEdgeDeclaration& declaration, const AssetRegistry::FDeclaredSpelling& spelled) const
    {
        if (declaration.kind == EAssetEdgeKind::Asset) {
            return AssetNodeKey::ofAsset(declaration.uuid);
        }
        // The mount table owns spelling -> file and the registry owns file -> uuid,
        // so a literal that says `Project:Textures/a.png` lands on that texture
        // whatever root it came from. A spelling that names nothing stays a path.
        if (spelled.uuid.has_value()) {
            return AssetNodeKey::ofAsset(*spelled.uuid);
        }
        // One file has one spelling in the graph: the deepest mount's.
        if (!spelled.canonicalSpelling.empty()) {
            return AssetNodeKey::ofPath(spelled.canonicalSpelling);
        }
        return AssetNodeKey::ofPath(canonicalizeAssetPath(declaration.path));
    }

    void diagnose(EAssetDependencyDiagnosticCode code,
                  const std::string&              ownerPath,
                  std::string                     origin,
                  std::string                     message)
    {
        AssetDependencyDiagnostic diagnostic;
        diagnostic.code      = code;
        diagnostic.ownerPath = ownerPath;
        diagnostic.origin    = std::move(origin);
        diagnostic.message   = std::move(message);
        _report.diagnostics.push_back(std::move(diagnostic));
    }
};

} // namespace

AssetDependencyReport scanAssetDependencies(const AssetRegistry& registry, AssetIndex& index, const std::string& path)
{
    ScanRun run(registry, index);
    run.scan(path, /*diagnoseMissingProducer=*/true);
    return run.finish();
}

AssetDependencyReport scanRegisteredAssetDependencies(const AssetRegistry&           registry,
                                                      AssetIndex&                     index,
                                                      const std::vector<std::string>& documentOwners,
                                                      const DerivedCache*             derived)
{
    // One nomination per canonical spelling; the stricter flag wins when the
    // same file arrives both as a registry record and as an explicit owner.
    std::map<std::string, std::pair<std::string, bool>> nominations;
    const auto nominate = [&nominations](const std::string& path, bool mustHaveProducer) {
        const std::string canonical = canonicalizeAssetPath(path);
        const auto insertion = nominations.emplace(canonical, std::make_pair(path, mustHaveProducer));
        if (!insertion.second && mustHaveProducer) {
            insertion.first->second.second = true;
        }
    };

    for (const AssetRecord& record : registry.records()) {
        if (!record.hasSource || record.sourcePath.empty()) {
            continue; // the registry already diagnosed a record with no source
        }
        // A native document carries its identity in its own head, so its format is
        // authored data that can always declare references: no producer there is a
        // coverage gap. A source asset without a producer is not diagnosed.
        nominate(record.sourcePath, !record.hasSidecar);
    }
    for (const std::string& owner : documentOwners) {
        nominate(owner, true);
    }

    ScanRun run(registry, index);
    for (const auto& [canonical, nomination] : nominations) {
        (void)canonical;
        run.scan(nomination.first, nomination.second);
    }

    // Derived prefab/material products carry references that do not exist on
    // the source disk: a prefab names Mesh/Skin/Animation/Material child uuids,
    // and a material names its texture uuids. Register those edges under the
    // product's own uuid so closureOf() reaches them from the scene's prefab
    // reference, while unreferenced child materials stay outside the closure.
    if (derived != nullptr) {
        for (const AssetRecord& record : registry.records()) {
            if (!record.ownerUuid.isNil() || record.meta.subassets.empty()) {
                continue;
            }
            FDerivedCurrent  current;
            FDerivedManifest manifest;
            std::string      error;
            if (!derived->loadCurrent(record.uuid, current, error) ||
                !derived->loadManifest(record.uuid, current, manifest, error)) {
                continue;
            }
            for (const auto& [productUuidText, product] : manifest.products) {
                if (product.format != "prefab-v1" && product.format != "material-v1") {
                    continue;
                }
                AssetId     productUuid;
                std::string uuidError;
                if (!AssetId::parse(productUuidText, productUuid, uuidError)) {
                    continue;
                }
                std::filesystem::path productFile;
                bool                  bSource = false;
                if (!derived->productPath(record.uuid, current, product, productFile, bSource, error) ||
                    bSource) {
                    continue;
                }
                run.scanDerivedProduct(productUuid, productFile.string(), product.format);
            }
        }
    }
    return run.finish();
}

} // namespace ya
