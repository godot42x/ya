#include "Resource/Core/Tooling/AssetOperations.h"

#include "Core/Common/AssetDependencyProducer.h"
#include "Core/Common/AssetRef.h"
#include "Core/System/VirtualFileSystem.h"
#include "Resource/Core/Meta/AssetDependencyScan.h"
#include "Resource/Core/Meta/AssetRegistry.h"

#include <algorithm>
#include <algorithm>
#include <filesystem>
#include <optional>
#include <system_error>

namespace ya
{

namespace
{

namespace fs = std::filesystem;

constexpr std::string_view kSidecarSuffix = ".ya-meta.json";

// Component-wise containment, so `/a/b` contains `/a/b/c` but not `/a/bc`.
bool pathHasPrefix(const std::string& root, const std::string& path)
{
    std::error_code ec;
    const fs::path  canonicalRoot  = fs::weakly_canonical(fs::path(root), ec);
    ec.clear();
    const fs::path canonicalChild  = fs::weakly_canonical(fs::path(path), ec);
    const fs::path normalRoot      = (canonicalRoot.empty() ? fs::path(root) : canonicalRoot).lexically_normal();
    const fs::path normalChild     = (canonicalChild.empty() ? fs::path(path) : canonicalChild).lexically_normal();
    auto           childPart       = normalChild.begin();
    for (auto rootPart = normalRoot.begin(); rootPart != normalRoot.end(); ++rootPart) {
        if (childPart == normalChild.end() || *childPart != *rootPart) {
            return false;
        }
        ++childPart;
    }
    return true;
}

struct FScanned
{
    AssetRegistry         registry;
    AssetIndex            index;
    AssetDependencyReport report;
    std::size_t           assetCount  = 0;
    std::string           projectRoot; // the Content mount root, when the table has one
    bool                  bScanned    = false;
};

EAssetFindingSeverity severityOf(EAssetDependencyDiagnosticCode code)
{
    switch (code) {
        case EAssetDependencyDiagnosticCode::MissingProducer: {
            return EAssetFindingSeverity::Warning;
        }
        case EAssetDependencyDiagnosticCode::UnreadableReferrer: {
            return EAssetFindingSeverity::Warning;
        }
        case EAssetDependencyDiagnosticCode::MalformedDocument: {
            return EAssetFindingSeverity::Error;
        }
        case EAssetDependencyDiagnosticCode::ProducerFailed: {
            return EAssetFindingSeverity::Warning;
        }
        case EAssetDependencyDiagnosticCode::UnregisteredSchema: {
            return EAssetFindingSeverity::Warning;
        }
        case EAssetDependencyDiagnosticCode::UnclassifiedPayload: {
            return EAssetFindingSeverity::Warning;
        }
        case EAssetDependencyDiagnosticCode::UnresolvedReference: {
            return EAssetFindingSeverity::Error;
        }
        case EAssetDependencyDiagnosticCode::KindMismatch: {
            return EAssetFindingSeverity::Error;
        }
        case EAssetDependencyDiagnosticCode::MalformedSpelling: {
            return EAssetFindingSeverity::Error;
        }
        case EAssetDependencyDiagnosticCode::MissingMount: {
            return EAssetFindingSeverity::Error;
        }
    }
    return EAssetFindingSeverity::Warning;
}

// Contract 6.1 makes every registry diagnostic an error: each one means the
// involved uuid must not be resolved.
const char* nameOf(EAssetDiagnosticCode code)
{
    switch (code) {
        case EAssetDiagnosticCode::DuplicateUuid: {
            return "DuplicateUuid";
        }
        case EAssetDiagnosticCode::InvalidSidecar: {
            return "InvalidSidecar";
        }
        case EAssetDiagnosticCode::SidecarWithoutSource: {
            return "SidecarWithoutSource";
        }
        case EAssetDiagnosticCode::InvalidNativeDocument: {
            return "InvalidNativeDocument";
        }
    }
    return "Unknown";
}

const char* nameOf(EAssetDependencyDiagnosticCode code)
{
    switch (code) {
        case EAssetDependencyDiagnosticCode::MissingProducer: {
            return "MissingProducer";
        }
        case EAssetDependencyDiagnosticCode::UnreadableReferrer: {
            return "UnreadableReferrer";
        }
        case EAssetDependencyDiagnosticCode::MalformedDocument: {
            return "MalformedDocument";
        }
        case EAssetDependencyDiagnosticCode::ProducerFailed: {
            return "ProducerFailed";
        }
        case EAssetDependencyDiagnosticCode::UnregisteredSchema: {
            return "UnregisteredSchema";
        }
        case EAssetDependencyDiagnosticCode::UnclassifiedPayload: {
            return "UnclassifiedPayload";
        }
        case EAssetDependencyDiagnosticCode::UnresolvedReference: {
            return "UnresolvedReference";
        }
        case EAssetDependencyDiagnosticCode::KindMismatch: {
            return "KindMismatch";
        }
        case EAssetDependencyDiagnosticCode::MalformedSpelling: {
            return "MalformedSpelling";
        }
        case EAssetDependencyDiagnosticCode::MissingMount: {
            return "MissingMount";
        }
    }
    return "Unknown";
}

FAssetFinding makeFinding(EAssetFindingSeverity severity,
                          const char*          code,
                          std::string          owner,
                          std::string          origin,
                          std::string          message)
{
    FAssetFinding finding;
    finding.severity = severity;
    finding.code     = code;
    finding.owner    = std::move(owner);
    finding.origin   = std::move(origin);
    finding.message  = std::move(message);
    return finding;
}

// A content tree has a Content path component. Engine source, shaders, tools
// and tests do not: they may contain .lua (build scripts) or JSON that happens
// to match a producer suffix, but they are not authored content. This is the one
// guard that keeps a build script from becoming an asset edge when the caller
// points a content-root scan too high up the tree.
bool isContentTree(const std::string& root)
{
    std::error_code             ec;
    const fs::path              absolute = fs::absolute(root, ec).lexically_normal();
    const fs::path              path     = ec ? fs::path(root) : absolute;
    for (const fs::path& part : path) {
        if (part == "Content") {
            return true;
        }
    }
    return false;
}

// Files the producer registry covers that are not assets yet. An owner that is an
// asset is already nominated by the registry scan, so this only adds documents.
// No suffix list lives here: the producer registry answers "can this refer" and
// the registry answers "is this an asset".
void collectUnclaimedOwners(const std::string&        root,
                            const AssetRegistry&      registry,
                            std::vector<std::string>& out)
{
    std::error_code                       ec;
    const fs::recursive_directory_iterator end;
    for (fs::recursive_directory_iterator it(fs::path(root),
                                             fs::directory_options::skip_permission_denied,
                                             ec);
         !ec && it != end;
         it.increment(ec)) {
        std::error_code entryEc;
        if (!it->is_regular_file(entryEc) || entryEc) {
            continue;
        }
        const std::string path = it->path().string();
        if (!hasAssetDependencyProducer(path) || registry.findByPath(path) != nullptr) {
            continue;
        }
        out.push_back(path);
    }
}

} // namespace

std::size_t FAssetCheckReport::errorCount() const
{
    return static_cast<std::size_t>(std::count_if(
        findings.begin(), findings.end(), [](const FAssetFinding& finding) {
            return finding.severity == EAssetFindingSeverity::Error;
        }));
}

std::size_t FAssetCheckReport::warningCount() const
{
    return findings.size() - errorCount();
}

std::string AssetOperations::describeNodeKey(const AssetNodeKey& node)
{
    if (node.isAsset()) {
        return "asset:" + node.assetId().toString();
    }
    return "path:" + node.path();
}

AssetOperations::AssetOperations(FOptions options)
    : _options(std::move(options))
{
}
namespace
{

// The VFS the scan and the spellings share. The mount table is that map, so the
// tool asks the file layer where `Project:` and `Engine:` point instead of
// carrying a second copy of the table.
struct FMounts
{
    VirtualFileSystem        vfs;
    std::vector<std::string> roots;       // registered roots that exist on disk
    std::string              projectRoot; // the content root, empty when missing
};

// `--content-root` is a disk path (a tool argument, not a spelling): the project
// root it belongs to becomes `Project://`, and the content root itself
// `ProjectContent://`.
FMounts mountContent(const AssetOperations::FOptions& options)
{
    FMounts        mounts;
    const fs::path contentRoot = fs::path(options.contentRoot);
    const fs::path projectRoot =
        contentRoot.filename() == "Content" ? contentRoot.parent_path() : contentRoot;
    const std::vector<fs::path> registered =
        ya::mountProjectRoots(mounts.vfs, projectRoot, options.engineRoot);
    std::error_code ec;

    // The scan roots are CONTENT roots, not every VFS mount. The project and
    // engine mounts are for spelling resolution; scanning the whole project or
    // engine tree would hand xmake/test files to the .lua producer and turn
    // build scripts into asset edges (the false positives this command exists
    // to avoid). Engine content is included explicitly when it is a real root.
    const fs::path absoluteContent = fs::absolute(contentRoot, ec).lexically_normal();
    ec.clear();
    if (fs::is_directory(absoluteContent, ec) && !ec) {
        mounts.roots.push_back(absoluteContent.string());
    }
    if (const FMountPoint* engineMount = mounts.vfs.getMountPoint(ya::kEngineMountName)) {
        const fs::path engineContent = (engineMount->root / "Content").lexically_normal();
        std::error_code contentEc;
        if (fs::is_directory(engineContent, contentEc) && !contentEc &&
            engineContent != absoluteContent) {
            mounts.roots.push_back(engineContent.string());
        }
    }
    mounts.projectRoot = mounts.roots.empty() ? std::string{} : mounts.roots.front();
    return mounts;
}

// Filled in place: the registry and the index own locks, so a scan is never
// copied around.
void scanContent(const FMounts& mounts, FScanned& out)
{
    if (mounts.roots.empty()) {
        return;
    }
    out.registry.setMountTable(&mounts.vfs);
    out.registry.scanRoots(mounts.roots);
    std::vector<std::string> owners;
    for (const std::string& root : mounts.roots) {
        if (isContentTree(root)) {
            collectUnclaimedOwners(root, out.registry, owners);
        }
    }
    out.report      = scanRegisteredAssetDependencies(out.registry, out.index, owners);
    out.assetCount  = out.registry.recordCount();
    out.projectRoot = mounts.projectRoot;
    out.bScanned    = true;
}

// Assets belong to the mount they live under: the project root owns what it
// content-roots, the engine owns what comes with the engine. A check that mixed
// them would make "this project grew 6 assets" mean "the engine mount appeared".
void countAssets(const FScanned& scanned, FAssetCheckReport& report)
{
    for (const AssetRecord& record : scanned.registry.records()) {
        if (!scanned.projectRoot.empty() && pathHasPrefix(scanned.projectRoot, record.sourcePath)) {
            report.projectAssetCount += 1;
        }
        else {
            report.engineAssetCount += 1;
        }
    }
    report.assetCount = report.projectAssetCount + report.engineAssetCount;
}

// A spelling the file layer cannot read is reported, never repaired: `Mount:/path`
// sends the reader to the filesystem root, and a spelling with no mount has no
// default to fall back on.
std::optional<FAssetFinding> spellingFinding(const FMounts& mounts, const std::string& spelling)
{
    const ya::FSpellingResolution check = mounts.vfs.resolveSpelling(spelling);
    if (check.issue == ya::ESpellingIssue::MissingMount) {
        return makeFinding(EAssetFindingSeverity::Error,
                           "MissingMount",
                           spelling,
                           {},
                           "spelling '" + spelling +
                               "' names no mount; write 'ProjectContent://...' for content, "
                               "'Project://...' for the rest of the project or 'Engine://...' for engine content");
    }
    if (check.issue == ya::ESpellingIssue::OutsideMount) {
        return makeFinding(EAssetFindingSeverity::Error,
                           "OutsideMount",
                           spelling,
                           {},
                           "spelling '" + spelling + "' climbs out of every mount root; " +
                               "a mount spelling cannot point above its own root");
    }
    if (check.issue == ya::ESpellingIssue::Malformed) {
        return makeFinding(EAssetFindingSeverity::Error,
                           "MalformedSpelling",
                           spelling,
                           {},
                           "spelling '" + spelling + "' cannot be read; write '" + check.corrected +
                               "' (a mount spelling is <mount>://<relative>, one form only)");
    }
    return std::nullopt;
}

// The mount table turns a spelling into a file; a spelling that already names a
// file passes through, so the tool accepts what a document wrote and what the
// scan shows.
std::string resolveSpelling(const FMounts& mounts, const std::string& spelling)
{
    std::error_code ec;
    const fs::path  translated = mounts.vfs.translatePath(spelling);
    if (!translated.empty() && fs::exists(translated, ec) && !ec) {
        return translated.lexically_normal().string();
    }
    if (fs::exists(fs::path(spelling), ec) && !ec) {
        return fs::path(spelling).lexically_normal().string();
    }
    return translated.lexically_normal().string();
}

FAssetNodeDescription describeNode(const AssetRegistry& registry,
                                   const AssetIndex&     index,
                                   const AssetNodeKey&   node)
{
    FAssetNodeDescription description;
    description.nodeKey = AssetOperations::describeNodeKey(node);
    description.label   = node.isAsset() ? node.assetId().toString() : node.path();
    if (node.isAsset()) {
        if (const AssetRecord* record = registry.findByUuid(node.assetId())) {
            description.assetType  = record->type;
            description.sourcePath = record->sourcePath;
        }
    }
    else {
        description.sourcePath = node.path();
    }
    description.bOwnsEdges = !index.dependenciesOf(node).empty();
    return description;
}

// A uuid resolves to its asset node; anything else is a spelling (declared or
// already path-shaped) that resolves to an asset when the registry owns it and
// to a plain path node otherwise.
std::optional<AssetNodeKey> nodeForQuery(const AssetRegistry& registry,
                                         const FMounts&       mounts,
                                         const std::string&   query)
{
    AssetId          uuid;
    std::string      parseError;
    if (AssetId::parse(query, uuid, parseError)) {
        return AssetNodeKey::ofAsset(uuid);
    }

    const std::string spelling = resolveSpelling(mounts, query);
    if (const std::optional<AssetId> known = registry.uuidForPath(spelling)) {
        return AssetNodeKey::ofAsset(*known);
    }
    return AssetNodeKey::ofPath(canonicalizeAssetPath(spelling));
}

} // namespace

FAssetCheckReport AssetOperations::check()
{
    FAssetCheckReport report;
    report.contentRoot = _options.contentRoot;

    const FMounts mounts = mountContent(_options);
    report.roots         = mounts.roots;
    if (report.roots.empty()) {
        report.findings.push_back(makeFinding(EAssetFindingSeverity::Error,
                                              "ContentRootMissing",
                                              _options.contentRoot,
                                              {},
                                              "content root is not a readable directory"));
        return report;
    }

    FScanned scanned;
    scanContent(mounts, scanned);
    if (!scanned.bScanned) {
        report.findings.push_back(makeFinding(EAssetFindingSeverity::Error,
                                              "ContentRootMissing",
                                              _options.contentRoot,
                                              {},
                                              "content root is not a readable directory"));
        return report;
    }

    report.bScanned = true;
    countAssets(scanned, report);
    report.edgeCount  = scanned.index.edgeCount();
    report.declarationCount = scanned.report.declarationCount;
    report.sceneScriptDeclarations = scanned.report.sceneScriptDeclarations;
    report.sceneScriptEdges = scanned.report.sceneScriptEdges;

    for (const AssetDependencyOwnerEdges& owner : scanned.report.ownerEdges) {
        const std::string producer = owner.producer.empty() ? "(none)" : owner.producer;
        report.edgesByProducer[producer] += owner.edgeCount;
        for (const std::string& root : report.roots) {
            if (pathHasPrefix(root, owner.ownerPath)) {
                auto rootEntry = std::find_if(
                    report.edgesByRoot.begin(), report.edgesByRoot.end(),
                    [&root](const std::pair<std::string, std::size_t>& entry) { return entry.first == root; });
                if (rootEntry == report.edgesByRoot.end()) {
                    report.edgesByRoot.emplace_back(root, owner.edgeCount);
                }
                else {
                    rootEntry->second += owner.edgeCount;
                }
                break;
            }
        }
    }

    for (const AssetDiagnostic& diagnostic : scanned.registry.diagnostics()) {
        report.findings.push_back(makeFinding(EAssetFindingSeverity::Error,
                                              nameOf(diagnostic.code),
                                              diagnostic.path,
                                              {},
                                              diagnostic.message));
    }
    for (const AssetDependencyDiagnostic& diagnostic : scanned.report.diagnostics) {
        report.findings.push_back(makeFinding(severityOf(diagnostic.code),
                                              nameOf(diagnostic.code),
                                              diagnostic.ownerPath,
                                              diagnostic.origin,
                                              diagnostic.message));
    }
    return report;
}

FAssetWhereReport AssetOperations::where(const std::string& query)
{
    FAssetWhereReport report;
    const FMounts mounts = mountContent(_options);
    // A uuid is an identity query, not a spelling: only a path query has to name
    // a mount. Rejecting uuids here would make where<uuid> depend on a path.
    AssetId     queryId;
    std::string parseError;
    if (!AssetId::parse(query, queryId, parseError)) {
        if (const std::optional<FAssetFinding> flawed = spellingFinding(mounts, query)) {
            report.findings.push_back(*flawed);
            return report;
        }
    }
    FScanned          scanned;
    scanContent(mounts, scanned);
    if (!scanned.bScanned) {
        return report;
    }
    const std::optional<AssetNodeKey> node = nodeForQuery(scanned.registry, mounts, query);
    if (!node) {
        return report;
    }

    report.bFound  = true;
    report.subject = describeNode(scanned.registry, scanned.index, *node);
    for (const AssetNodeKey& dependency : scanned.index.dependenciesOf(*node)) {
        report.forward.push_back(describeNode(scanned.registry, scanned.index, dependency));
    }
    for (const AssetNodeKey& referencer : scanned.index.referencersOf(*node)) {
        report.referencers.push_back(describeNode(scanned.registry, scanned.index, referencer));
    }
    return report;
}
} // namespace ya
