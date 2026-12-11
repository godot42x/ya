#include "Resource/Core/Tooling/AssetOperations.h"

#include "Core/Common/AssetDependencyProducer.h"
#include "Core/Common/AssetRef.h"
#include "Core/Common/AssetTypeRegistry.h"
#include "Core/Os/InstanceRegistry.h"
#include "Core/Os/OsProcessLock.h"
#include "Core/System/VirtualFileSystem.h"
#include "Resource/Core/Material/MaterialDocument.h"
#include "Resource/Core/Meta/AssetDependencyScan.h"
#include "Resource/Core/Meta/AssetImport.h"
#include "Resource/Core/Meta/AssetImporter.h"
#include "Resource/Core/Meta/AssetMeta.h"
#include "Resource/Core/Meta/AssetRegistry.h"
#include "Resource/Core/Meta/DerivedCache.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <optional>
#include <set>
#include <system_error>

namespace ya
{

namespace
{

namespace fs = std::filesystem;

constexpr std::string_view kToolSidecarSuffix = ".ya-meta.json";

// Component-wise containment, so `/a/b` contains `/a/b/c` but not `/a/bc`.
bool toolPathHasPrefix(const std::string& root, const std::string& path)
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

// Contract 6.1 makes registry diagnostics errors except UpstreamChanged: the
// override still resolves and only warns that its basedOn snapshot is stale.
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
        case EAssetDiagnosticCode::UpstreamChanged: {
            return "UpstreamChanged";
        }
        case EAssetDiagnosticCode::ConflictingExternalUuid: {
            return "ConflictingExternalUuid";
        }
        case EAssetDiagnosticCode::InvalidNativeDocument: {
            return "InvalidNativeDocument";
        }
        case EAssetDiagnosticCode::InvalidAssetPath: {
            return "InvalidAssetPath";
        }
    }
    return "Unknown";
}

EAssetFindingSeverity severityOf(EAssetDiagnosticCode code)
{
    return code == EAssetDiagnosticCode::UpstreamChanged ? EAssetFindingSeverity::Warning
                                                         : EAssetFindingSeverity::Error;
}

/// Quote one argument for the shell this host actually has. POSIX wraps in single
/// quotes and escapes an embedded one as '\''; there is no equivalent escape
/// inside cmd.exe double quotes, so Windows keeps it simple and refuses the
/// characters cmd would interpret (a git path containing them is far rarer than
/// the build ever needing one).
std::string shellQuoteSingle(const std::string& text)
{
#if defined(_WIN32)
    std::string quoted = "\"";
    for (char ch : text) {
        if (ch == '"' || ch == '%' || ch == '^' || ch == '&' || ch == '|' || ch == '<' || ch == '>') {
            continue;
        }
        quoted += (ch == '/') ? '\\' : ch;
    }
    quoted += "\"";
    return quoted;
#else
    std::string quoted = "'";
    for (char ch : text) {
        if (ch == '\'') {
            quoted += "'\\''";
        }
        else {
            quoted += ch;
        }
    }
    quoted += "'";
    return quoted;
#endif
}

/// popen/pclose are POSIX; MSVC spells them with a leading underscore.
FILE* openCommandPipe(const char* command)
{
#if defined(_WIN32)
    return ::_popen(command, "r");
#else
    return ::popen(command, "r");
#endif
}

int closeCommandPipe(FILE* pipe)
{
#if defined(_WIN32)
    return ::_pclose(pipe);
#else
    return ::pclose(pipe);
#endif
}

/// Discard the child's stderr: cmd.exe has no "2>/dev/null", and a bare
/// "2>NUL" is only valid there.
const char* commandStderrRedirect()
{
#if defined(_WIN32)
    return " 2>NUL";
#else
    return " 2>/dev/null";
#endif
}

/// A sidecar whose source file is gone is an error unless the author asked git
/// to ignore that missing source (generated/intermediate models). Reach for git
/// only when such a diagnostic already fired, so a normal scan never shells out.
bool isGitIgnored(const std::string& path)
{
    if (path.empty()) {
        return false;
    }
    std::error_code ec;
    const fs::path absolute = fs::absolute(fs::path(path), ec).lexically_normal();
    if (ec || absolute.empty()) {
        return false;
    }
    // `git -C` needs a directory that exists. A gitignored source may be gone
    // together with every directory that held it, and the ignore rule still
    // covers its path, so ask from the nearest existing ancestor instead of
    // concluding the source is not ignored.
    fs::path directory = absolute.parent_path();
    for (int depth = 0; depth < 64 && !directory.empty(); ++depth) {
        ec.clear();
        if (fs::is_directory(directory, ec) && !ec) {
            const std::string command = "git -C " + shellQuoteSingle(directory.string()) + " check-ignore -q -- " +
                                        shellQuoteSingle(absolute.string()) + commandStderrRedirect();
            FILE* pipe = openCommandPipe(command.c_str());
            if (pipe == nullptr) {
                return false;
            }
            return closeCommandPipe(pipe) == 0;
        }
        const fs::path parent = directory.parent_path();
        if (parent == directory) {
            break;
        }
        directory = parent;
    }
    return false;
}

/// Severity for one registry diagnostic. Only SidecarWithoutSource is
/// downgraded, and only when the missing source is gitignored: an unignored
/// missing source stays a hard error.
EAssetFindingSeverity diagnosticSeverity(const AssetDiagnostic& diagnostic)
{
    if (diagnostic.code == EAssetDiagnosticCode::SidecarWithoutSource && isGitIgnored(diagnostic.path)) {
        return EAssetFindingSeverity::Warning;
    }
    return severityOf(diagnostic.code);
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
bool isEngineContentRoot(const AssetOperations::FOptions& options);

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
    const fs::path projectRoot = options.projectRoot.empty() ? contentRoot : fs::path(options.projectRoot);
    ya::mountProjectMounts(mounts.vfs, projectRoot, contentRoot, options.engineRoot);
    // Engine/Content is itself the project content root when the tool targets
    // engine content; mount its read-only engine view explicitly so Engine://
    // spellings still translate.
    if (isEngineContentRoot(options) && mounts.vfs.getMountPoint(ya::kEngineMountName) == nullptr) {
        mounts.vfs.mount(ya::kEngineMountName, options.engineRoot, 2, true);
    }

    // The scan roots are content roots, not every VFS mount. The project and
    // engine mounts are for spelling resolution; scanning the whole project or
    // engine tree would hand xmake/test files to the .lua producer and turn
    // build scripts into asset edges.
    mounts.roots.clear();
    std::error_code ec;
    const fs::path absoluteContent = fs::absolute(contentRoot, ec).lexically_normal();
    if (fs::is_directory(absoluteContent, ec) && !ec) {
        mounts.roots.push_back(absoluteContent.string());
    }
    if (const FMountPoint* engineMount = mounts.vfs.getMountPoint(ya::kEngineMountName)) {
        const fs::path engineContent = (engineMount->root / "Content").lexically_normal();
        std::error_code contentEc;
        if (fs::is_directory(engineContent, contentEc) && !contentEc && engineContent != absoluteContent) {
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
    out.registry.scanProject(mounts.vfs);
    std::vector<std::string> owners;
    for (const std::string& root : mounts.roots) {
        collectUnclaimedOwners(root, out.registry, owners);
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
        if (!scanned.projectRoot.empty() && toolPathHasPrefix(scanned.projectRoot, record.sourcePath)) {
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

struct FWritePath
{
    FPath              path;
    std::string        physical;
    std::string        canonicalSpelling;
    const FMountPoint* mount = nullptr;
};

struct FWriteAuthority
{
    bool                     bEngineContent = false;
    bool                     bBlocked       = false;
    std::vector<std::string> blockers;
};

std::string canonicalDiskPath(const std::filesystem::path& path)
{
    std::error_code             ec;
    const std::filesystem::path canonical = std::filesystem::weakly_canonical(path, ec);
    const std::filesystem::path result    = ec ? path.lexically_normal() : canonical;
    return result.generic_string();
}

bool sameDiskPath(const std::string& a, const std::string& b)
{
    if (a.empty() || b.empty()) {
        return false;
    }
    return canonicalDiskPath(std::filesystem::path(a)) == canonicalDiskPath(std::filesystem::path(b));
}

bool isEngineContentRoot(const AssetOperations::FOptions& options)
{
    if (options.engineRoot.empty() || options.contentRoot.empty()) {
        return false;
    }
    return sameDiskPath(options.contentRoot,
                        (std::filesystem::path(options.engineRoot) / "Content").string());
}

std::optional<FAssetFinding> validateWriteSpelling(const FMounts&     mounts,
                                                   const std::string& spelling,
                                                   bool               bTarget,
                                                   bool               bEngineContent,
                                                   FWritePath&        out)
{
    const FSpellingResolution resolved = mounts.vfs.resolveSpelling(spelling);
    if (resolved.issue == EPathIssue::MissingMount) {
        return makeFinding(EAssetFindingSeverity::Error,
                           "MissingMount",
                           spelling,
                           {},
                           "spelling '" + spelling + "' names no mount");
    }
    if (resolved.issue == EPathIssue::OutsideMount) {
        return makeFinding(EAssetFindingSeverity::Error,
                           "OutsideMount",
                           spelling,
                           {},
                           "spelling '" + spelling + "' climbs out of every mount root");
    }
    if (resolved.issue == EPathIssue::Malformed) {
        return makeFinding(EAssetFindingSeverity::Error,
                           "MalformedSpelling",
                           spelling,
                           {},
                           "spelling '" + spelling + "' cannot be read; write '" + resolved.corrected + "'");
    }

    out.path              = resolved.path;
    out.physical          = mounts.vfs.translatePath(out.path).lexically_normal().string();
    out.canonicalSpelling = out.path.toString();
    out.mount             = mounts.vfs.getMountPoint(out.path.mount);
    if (out.mount == nullptr) {
        return makeFinding(EAssetFindingSeverity::Error,
                           "MissingMount",
                           spelling,
                           {},
                           "spelling '" + spelling + "' names no registered mount");
    }
    if (out.mount->readOnly && !bEngineContent) {
        const char* code = bTarget ? "ReadOnlyTarget" : "ReadOnlySource";
        return makeFinding(EAssetFindingSeverity::Error,
                           code,
                           spelling,
                           {},
                           std::string(bTarget ? "target" : "source") + " mount '" +
                               out.path.mount.toString() +
                               "' is read-only; engine content is written only with --content-root <Engine/Content>");
    }
    return std::nullopt;
}

bool recordMatchesProject(const Os::FInstanceRecord& record,
                          const std::string&         projectFile,
                          const std::string&         projectRoot)
{
    if (record.project.empty()) {
        return false;
    }
    if (!projectFile.empty() && sameDiskPath(record.project, projectFile)) {
        return true;
    }
    if (!projectRoot.empty()) {
        return sameDiskPath(std::filesystem::path(record.project).parent_path().string(), projectRoot);
    }
    return false;
}

FWriteAuthority inspectWriteAuthority(const AssetOperations::FOptions& options,
                                      const std::string&               contentRoot)
{
    FWriteAuthority authority;
    authority.bEngineContent = isEngineContentRoot(options);

    for (const Os::FInstanceRecord& record : Os::listInstanceRecords()) {
        if (record.key.empty()) {
            continue;
        }
        // A record outlives a killed process; only the claim lock proves a live
        // holder. Acquiring and immediately releasing a stale key is harmless.
        Os::ProcessLock probe;
        uint32_t        ownerPid = 0;
        if (probe.tryAcquire(record.key, ownerPid)) {
            probe.release();
            continue;
        }
        if (!authority.bEngineContent &&
            !recordMatchesProject(record, options.projectFile, options.projectRoot)) {
            continue;
        }

        authority.bBlocked = true;
        const uint32_t pid = record.pid != 0 ? record.pid : ownerPid;
        authority.blockers.push_back("pid=" + std::to_string(pid) + " mode=" + record.mode +
                                     " controlPort=" + std::to_string(record.controlPort) +
                                     (record.project.empty() ? "" : " project=" + record.project));
    }
    (void)contentRoot;
    return authority;
}

void applyAuthorityFailure(const FWriteAuthority& authority, const std::string& contentRoot, FAssetWriteReport& report)
{
    report.bContentRootInUse = true;
    report.refusal           = "content root '" + contentRoot + "' is in use";
    if (!authority.blockers.empty()) {
        report.refusal += " by live instance(s): ";
        for (std::size_t i = 0; i < authority.blockers.size(); ++i) {
            if (i != 0) {
                report.refusal += "; ";
            }
            report.refusal += authority.blockers[i];
        }
    }
    report.findings.push_back(makeFinding(EAssetFindingSeverity::Error,
                                          "ContentRootInUse",
                                          contentRoot,
                                          {},
                                          report.refusal));
}

bool acquireWriteLock(const std::string& contentRoot, Os::ProcessLock& lock, FAssetWriteReport& report)
{
    uint32_t ownerPid = 0;
    if (lock.tryAcquire("asset-write:" + canonicalDiskPath(contentRoot), ownerPid)) {
        return true;
    }
    report.bContentRootInUse = true;
    report.refusal           = "content root '" + contentRoot + "' is locked by another offline writer";
    if (ownerPid != 0) {
        report.refusal += " pid=" + std::to_string(ownerPid);
    }
    report.findings.push_back(makeFinding(EAssetFindingSeverity::Error,
                                          "ContentRootInUse",
                                          contentRoot,
                                          {},
                                          report.refusal));
    return false;
}


bool containsNode(const std::vector<FAssetNodeDescription>& nodes, const std::string& key)
{
    for (const FAssetNodeDescription& node : nodes) {
        if (node.nodeKey == key) {
            return true;
        }
    }
    return false;
}

std::vector<FAssetNodeDescription> describeReferencers(const FScanned& scanned, const AssetId& uuid)
{
    std::vector<FAssetNodeDescription> out;
    for (const AssetNodeKey& node : scanned.index.referencersOf(AssetNodeKey::ofAsset(uuid))) {
        out.push_back(describeNode(scanned.registry, scanned.index, node));
    }
    return out;
}

void appendScanFindings(const FScanned& scanned, std::vector<FAssetFinding>& findings)
{
    for (const AssetDiagnostic& diagnostic : scanned.registry.diagnostics()) {
        findings.push_back(makeFinding(diagnosticSeverity(diagnostic),
                                       nameOf(diagnostic.code),
                                       diagnostic.path,
                                       {},
                                       diagnostic.message));
    }
    for (const AssetDependencyDiagnostic& diagnostic : scanned.report.diagnostics) {
        findings.push_back(makeFinding(severityOf(diagnostic.code),
                                       nameOf(diagnostic.code),
                                       diagnostic.ownerPath,
                                       diagnostic.origin,
                                       diagnostic.message));
    }
}


/// Resolve one source spelling to its registered record. Import and the
/// settings command share the same spelling/scan/sidecar rules; this keeps the
/// source lookup from growing a second answer.
struct FSourceRecordLookup
{
    FScanned                   scanned;
    FWritePath                 writePath;
    const AssetRecord*         record = nullptr;
    std::vector<FAssetFinding> findings;
    bool                       bOk = false;
};

void resolveSourceRecord(const AssetOperations::FOptions& options, const std::string& spelling,
                         FSourceRecordLookup& lookup, bool bAllowReadOnly = false)
{
    const FMounts mounts = mountContent(options);
    if (mounts.roots.empty()) {
        lookup.findings.push_back(makeFinding(EAssetFindingSeverity::Error, "ContentRootMissing",
                                              options.contentRoot, {},
                                              "content root is not a readable directory"));
        return;
    }
    if (const auto finding = validateWriteSpelling(mounts, spelling, false,
                                                   isEngineContentRoot(options) || bAllowReadOnly,
                                                   lookup.writePath)) {
        lookup.findings.push_back(*finding);
        return;
    }
    if (lookup.writePath.mount == nullptr) {
        lookup.findings.push_back(makeFinding(EAssetFindingSeverity::Error, "MissingMount", spelling, {},
                                              "spelling names no registered mount"));
        return;
    }
    scanContent(mounts, lookup.scanned);
    const std::string sourcePath = canonicalDiskPath(lookup.writePath.physical);
    lookup.record = lookup.scanned.registry.findByPath(sourcePath);
    if (lookup.record == nullptr) {
        const std::optional<AssetTypeDesc> type = AssetTypeRegistry::get().findByPath(sourcePath);
        if (!type || type->isDocument ||
            (!type->needsSidecarIdentity && AssetImporterRegistry::get().find(type->name) == nullptr)) {
            lookup.findings.push_back(makeFinding(EAssetFindingSeverity::Error, "UnsupportedAsset", spelling, {},
                                                  "source has no registered asset type or identity mechanism"));
            return;
        }
        std::string error;
        if (!lookup.scanned.registry.ensureSidecarFor(sourcePath, error)) {
            lookup.findings.push_back(makeFinding(EAssetFindingSeverity::Error, "UnsupportedAsset", spelling, {},
                                                  error.empty() ? "source has no registered asset type" : error));
            return;
        }
        lookup.record = lookup.scanned.registry.findByPath(sourcePath);
    }
    if (lookup.record == nullptr) {
        lookup.findings.push_back(makeFinding(EAssetFindingSeverity::Error, "UnsupportedAsset", spelling, {},
                                              "source did not register an asset record"));
        return;
    }
    lookup.bOk = true;
}

std::optional<FAssetFinding> liveInstanceWarning(const AssetOperations::FOptions& options, const FMounts& mounts)
{
    const FWriteAuthority authority = inspectWriteAuthority(options, mounts.projectRoot);
    if (!authority.bBlocked) {
        return std::nullopt;
    }
    std::string message = "live instance owns this content; snapshot may be stale";
    if (!authority.blockers.empty()) {
        message += ": " + authority.blockers.front();
    }
    return makeFinding(EAssetFindingSeverity::Warning,
                       "LiveInstance",
                       mounts.projectRoot.empty() ? options.contentRoot : mounts.projectRoot,
                       {},
                       message);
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
            if (toolPathHasPrefix(root, owner.ownerPath)) {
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
        report.findings.push_back(makeFinding(diagnosticSeverity(diagnostic),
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
    if (const auto warning = liveInstanceWarning(_options, mounts); warning.has_value()) {
        report.findings.push_back(*warning);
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
    if (const auto warning = liveInstanceWarning(_options, mounts); warning.has_value()) {
        report.findings.push_back(*warning);
    }
    return report;
}

FAssetImportReport AssetOperations::importAll(bool bForce)
{
    FAssetImportReport report;
    const FMounts       mounts = mountContent(_options);
    report.contentRoot          = _options.contentRoot;
    if (mounts.roots.empty()) {
        report.findings.push_back(makeFinding(EAssetFindingSeverity::Error, "ContentRootMissing",
                                              _options.contentRoot, {},
                                              "content root is not a readable directory"));
        return report;
    }

    // Every non-document source gets an identity before the registry scan, not
    // just the importable ones: a script has no importer but is still referenced
    // by uuid from a scene, so it needs a sidecar exactly as a texture does.
    AssetRegistry sidecarRegistry;
    sidecarRegistry.setMountTable(&mounts.vfs);
    std::string engineContentRoot;
    if (const FMountPoint* engine = mounts.vfs.getMountPoint(kEngineMountName)) {
        engineContentRoot = (engine->root / "Content").lexically_normal().string();
    }
    for (const std::string& root : mounts.roots) {
        std::error_code walkError;
        for (std::filesystem::recursive_directory_iterator it(root, std::filesystem::directory_options::skip_permission_denied,
                                                              walkError),
             end;
             !walkError && it != end; it.increment(walkError)) {
            std::error_code entryError;
            if (!it->is_regular_file(entryError) || entryError) continue;
            const std::string path = it->path().string();
            // Engine content is read-only: never create a project-local external
            // sidecar just to make an engine asset importable. Its source-side
            // identity is owned by the engine tree.
            if (!engineContentRoot.empty() && toolPathHasPrefix(engineContentRoot, path)) {
                continue;
            }
            if (path.size() > std::string_view(".ya-meta.json").size() &&
                path.compare(path.size() - std::string_view(".ya-meta.json").size(),
                             std::string_view(".ya-meta.json").size(), ".ya-meta.json") == 0) {
                continue;
            }
            const std::optional<AssetTypeDesc> type = AssetTypeRegistry::get().findByPath(path);
            // Documents carry their own uuid and must not grow a sidecar. An
            // authored source whose references are uuids but has no importer
            // declares needsSidecarIdentity; imported resources get theirs from
            // the importer. A scene or .yaui is path-referenced and stays out.
            if (!type || type->isDocument) continue;
            if (!type->needsSidecarIdentity && AssetImporterRegistry::get().find(type->name) == nullptr) continue;
            std::error_code existsError;
            if (std::filesystem::exists(path + ".ya-meta.json", existsError) && !existsError) continue;
            std::string sidecarError;
            if (!sidecarRegistry.ensureSidecarFor(path, sidecarError)) {
                report.findings.push_back(makeFinding(EAssetFindingSeverity::Error, "SidecarFailed", path, {},
                                                      sidecarError.empty() ? "cannot create sidecar" : sidecarError));
            }
        }
    }

    // Import needs the registry, not the dependency graph: building the graph
    // resolves every scene reference against the Derived cache, which would flag
    // each not-yet-imported asset as a missing acquire before the loop below has
    // written its generation. check/where still build the full graph; import
    // scans the registry only.
    FScanned scanned;
    scanned.registry.setMountTable(&mounts.vfs);
    if (!scanned.registry.scanProject(mounts.vfs)) {
        report.findings.push_back(makeFinding(EAssetFindingSeverity::Error, "ContentRootMissing",
                                              _options.contentRoot, {}, "content root could not be scanned"));
        return report;
    }
    scanned.projectRoot = mounts.projectRoot;
    scanned.assetCount  = scanned.registry.recordCount();
    scanned.bScanned    = true;
    report.assetCount   = scanned.assetCount;

    DerivedCache cache(_options.derivedRoot);
    // Import texture sources before the importers that embed them: gltf/assimp
    // resolve image references through the runtime AssetRef while they import,
    // so the image's generation has to exist first. Everything else keeps scan
    // order (stable partition, not a sort).
    std::vector<const AssetRecord*> importOrder;
    importOrder.reserve(scanned.registry.records().size());
    for (const AssetRecord& record : scanned.registry.records()) {
        importOrder.push_back(&record);
    }
    auto isTextureType = [](const AssetRecord& record) {
        std::string type = record.type;
        std::transform(type.begin(), type.end(), type.begin(),
                       [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
        return type == "texture";
    };
    std::stable_partition(importOrder.begin(), importOrder.end(),
                          [&](const AssetRecord* record) { return isTextureType(*record); });
    for (const AssetRecord* recordPtr : importOrder) {
        const AssetRecord& record = *recordPtr;
        if (!record.hasSource || record.sourcePath.empty()) {
            ++report.skipped;
            continue;
        }
        std::string sourceSpelling;
        if (!engineContentRoot.empty() && toolPathHasPrefix(engineContentRoot, record.sourcePath) &&
            !_options.engineRoot.empty()) {
            std::error_code relativeError;
            const std::filesystem::path relative =
                std::filesystem::relative(record.sourcePath, _options.engineRoot, relativeError);
            if (!relativeError) {
                sourceSpelling = "Engine://" + relative.generic_string();
            }
        }
        if (sourceSpelling.empty()) {
            sourceSpelling = scanned.registry.canonicalSpellingForPath(record.sourcePath);
        }
        if (sourceSpelling.empty()) {
            sourceSpelling = record.sourcePath;
        }
        const FAssetImportResult result =
            AssetImportService::importAsset(record, sourceSpelling, cache, bForce, &scanned.registry);
        if (result.bImported) {
            ++report.imported;
        } else if (result.bUpToDate) {
            ++report.upToDate;
        } else if (result.bSkipped) {
            ++report.skipped;
        } else {
            ++report.failed;
            report.findings.push_back(makeFinding(EAssetFindingSeverity::Error, "ImportFailed",
                                                  sourceSpelling, {},
                                                  result.error.empty() ? "import failed" : result.error));
        }
    }
    return report;
}

FAssetSettingsReport AssetOperations::importSettings(const std::string& spelling)
{
    FAssetSettingsReport report;
    report.sourceSpelling = spelling;
    FSourceRecordLookup lookup;
    resolveSourceRecord(_options, spelling, lookup, true);
    report.findings = lookup.findings;
    if (!lookup.bOk) {
        return report;
    }
    report.sourcePath  = lookup.record->sourcePath;
    report.sidecarPath = lookup.record->sidecarPath;
    report.settings    = lookup.record->meta.settings;
    report.bExternal   = lookup.record->bExternalMeta || lookup.record->meta.bOverride;

    const IAssetImporter* importer = AssetImporterRegistry::get().find(lookup.record->type);
    if (importer == nullptr) {
        report.findings.push_back(makeFinding(EAssetFindingSeverity::Error, "NoImporter", spelling, {},
                                              "asset type has no registered importer"));
        return report;
    }
    if (importer->settingsType() == 0) {
        report.findings.push_back(makeFinding(EAssetFindingSeverity::Error, "NoImportSettings", spelling, {},
                                              "importer does not expose import settings"));
        return report;
    }
    report.importer = std::string(importer->typeName());
    return report;
}

FAssetSettingsReport AssetOperations::updateImportSettings(const std::string& spelling,
                                                           const nlohmann::json& overrides)
{
    FAssetSettingsReport report = importSettings(spelling);
    if (report.sourcePath.empty()) {
        return report;
    }
    if (!overrides.is_object()) {
        report.findings.push_back(makeFinding(EAssetFindingSeverity::Error, "InvalidImportSettings", spelling, {},
                                              "settings update must be a JSON object"));
        return report;
    }
    if (report.importer.empty()) {
        return report;
    }

    FSourceRecordLookup lookup;
    resolveSourceRecord(_options, spelling, lookup, true);
    if (!lookup.bOk) {
        report.findings = lookup.findings;
        return report;
    }
    if (lookup.record->sidecarPath.empty()) {
        report.findings.push_back(makeFinding(EAssetFindingSeverity::Error, "MissingSidecar", spelling, {},
                                              "source has no sidecar path"));
        return report;
    }

    const IAssetImporter* importer = AssetImporterRegistry::get().find(lookup.record->type);
    if (importer == nullptr || importer->settingsType() == 0) {
        report.findings.push_back(makeFinding(EAssetFindingSeverity::Error, "NoImportSettings", spelling, {},
                                              "importer does not expose import settings"));
        return report;
    }

    nlohmann::json merged = lookup.record->meta.settings;
    if (!merged.is_object()) {
        merged = nlohmann::json::object();
    }
    for (const auto& [key, value] : overrides.items()) {
        merged[key] = value;
    }

    // Validate through the importer's reflected type, but keep the sidecar
    // sparse: only the keys the caller set are written, defaults stay implicit.
    nlohmann::json normalized = merged;
    std::string    error;
    if (!normalizeImportSettings(importer->settingsType(), normalized, error)) {
        report.findings.push_back(makeFinding(EAssetFindingSeverity::Error, "InvalidImportSettings", spelling, {},
                                              error.empty() ? "invalid importer settings" : error));
        return report;
    }
    if (!report.bExternal) {
        report.settings = merged;
        if (merged == lookup.record->meta.settings) {
            return report;
        }
        AssetMeta meta = lookup.record->meta;
        meta.settings  = merged;
        meta.saveToFile(lookup.record->sidecarPath);
        report.bChanged = true;
        return report;
    }

    // External metadata is project-owned. An override sidecar extends the
    // read-only upstream with sparse overrides; an identity sidecar owns its
    // settings directly. Both are edited in place at their project path.
    AssetMeta external = AssetMeta::loadFromFile(report.sidecarPath);
    if (external.bOverride) {
        AssetMeta upstream = AssetMeta::loadFromFile(AssetMeta::metaPathFor(lookup.record->sourcePath));
        if (upstream.uuid.isNil()) {
            report.findings.push_back(makeFinding(EAssetFindingSeverity::Error, "MissingUpstream",
                                                  spelling, {},
                                                  "external override has no readable upstream sidecar"));
            return report;
        }
        nlohmann::json overrideValues =
            external.overrides.is_object() ? external.overrides : nlohmann::json::object();
        for (const auto& [key, value] : overrides.items()) {
            overrideValues[key] = value;
        }
        nlohmann::json effective =
            upstream.settings.is_object() ? upstream.settings : nlohmann::json::object();
        for (const auto& [key, value] : overrideValues.items()) {
            effective[key] = value;
        }
        nlohmann::json normalized = effective;
        std::string    error;
        if (!normalizeImportSettings(importer->settingsType(), normalized, error)) {
            report.findings.push_back(makeFinding(EAssetFindingSeverity::Error, "InvalidImportSettings",
                                                  spelling, {}, error));
            return report;
        }
        report.settings = effective;
        if (effective == lookup.record->meta.settings && external.basedOn == AssetMeta::stableHash(upstream)) {
            return report;
        }
        external.overrides = std::move(overrideValues);
        external.basedOn   = AssetMeta::stableHash(upstream);
        external.saveToFile(report.sidecarPath);
        report.bChanged = true;
        return report;
    }

    report.settings = merged;
    if (merged == external.settings) {
        return report;
    }
    external.settings = merged;
    external.saveToFile(report.sidecarPath);
    report.bChanged = true;
    return report;
}

FAssetImportReport AssetOperations::importAsset(const std::string& spelling, bool bForce)
{
    FAssetImportReport report;
    report.contentRoot = _options.contentRoot;
    FSourceRecordLookup lookup;
    resolveSourceRecord(_options, spelling, lookup);
    report.findings = lookup.findings;
    if (!lookup.bOk) {
        return report;
    }
    report.assetCount = 1;

    const IAssetImporter* importer = AssetImporterRegistry::get().find(lookup.record->type);
    // Documents already carry their own product (the source file); no importer
    // means there is nothing to derive, not an unsupported asset.
    if (importer == nullptr) {
        report.skipped = 1;
        return report;
    }

    std::string canonical = lookup.scanned.registry.canonicalSpellingForPath(lookup.record->sourcePath);
    if (canonical.empty()) {
        canonical = spelling;
    }
    DerivedCache cache(_options.derivedRoot);
    const FAssetImportResult result =
        AssetImportService::importAsset(*lookup.record, canonical, cache, bForce, &lookup.scanned.registry);
    if (result.bImported) {
        report.imported = 1;
    } else if (result.bUpToDate) {
        report.upToDate = 1;
    } else if (result.bSkipped) {
        report.skipped = 1;
    } else {
        report.failed = 1;
        report.findings.push_back(makeFinding(EAssetFindingSeverity::Error, "ImportFailed", spelling, {},
                                              result.error.empty() ? "import failed" : result.error));
    }
    return report;
}

bool FAssetDepsReport::hasErrors() const
{
    if (!missing.empty()) {
        return true;
    }
    for (const FAssetFinding& finding : diagnostics) {
        if (finding.severity == EAssetFindingSeverity::Error) {
            return true;
        }
    }
    return false;
}

FAssetDepsReport AssetOperations::dependencies()
{
    FAssetDepsReport report;
    report.contentRoot = _options.contentRoot;
    report.projectRoot = _options.projectRoot;
    report.engineRoot  = _options.engineRoot;

    FMounts mounts = mountContent(_options);
    if (mounts.roots.empty()) {
        report.diagnostics.push_back(makeFinding(EAssetFindingSeverity::Error, "ContentRootMissing",
                                                 _options.contentRoot, {}, "content root is not a readable directory"));
        return report;
    }
    report.contentRoot = mounts.projectRoot;
    if (!_options.projectRoot.empty() || !mounts.projectRoot.empty()) {
        std::error_code rootError;
        report.projectRoot = fs::absolute(_options.projectRoot.empty() ? mounts.projectRoot : _options.projectRoot, rootError)
                                .lexically_normal()
                                .string();
    }
    if (const FMountPoint* engine = mounts.vfs.getMountPoint(kEngineMountName); engine != nullptr) {
        report.engineRoot = engine->root.string();
    }

    for (const std::string& extra : _options.extraRoots) {
        fs::path path = extra;
        if (extra.find("://") != std::string::npos) {
            path = mounts.vfs.translatePath(extra);
        }
        else if (!path.is_absolute()) {
            path = fs::path(_options.projectRoot.empty() ? _options.contentRoot : _options.projectRoot) / path;
        }
        if (!path.empty()) {
            std::error_code ec;
            const fs::path absolute = fs::absolute(path, ec).lexically_normal();
            if (!ec && fs::is_directory(absolute, ec) && !ec) {
                mounts.roots.push_back(absolute.string());
            }
        }
    }

    AssetRegistry registry;
    registry.setMountTable(&mounts.vfs);
    if (!registry.scanProject(mounts.vfs)) {
        report.diagnostics.push_back(makeFinding(EAssetFindingSeverity::Error, "ContentRootMissing",
                                                 _options.contentRoot, {}, "content root could not be scanned"));
        return report;
    }

    AssetIndex index;
    std::vector<std::string> documentOwners;
    std::error_code walkError;
    for (fs::recursive_directory_iterator it(fs::path(_options.contentRoot),
                                             fs::directory_options::skip_permission_denied, walkError),
         end;
         !walkError && it != end; it.increment(walkError)) {
        std::error_code entryError;
        if (!it->is_regular_file(entryError) || entryError) continue;
        if (hasAssetDependencyProducer(it->path().filename().string())) {
            documentOwners.push_back(it->path().lexically_normal().string());
        }
    }
    DerivedCache derivedCache(_options.derivedRoot.empty() ? DerivedCache::defaultRoot()
                                                            : std::filesystem::path(_options.derivedRoot));
    const AssetDependencyReport dependencyReport =
        scanRegisteredAssetDependencies(registry, index, documentOwners, &derivedCache);

    auto appendDiagnostic = [&report](EAssetFindingSeverity severity, std::string code, std::string owner,
                                      std::string origin, std::string message) {
        report.diagnostics.push_back(FAssetFinding{severity, std::move(code), std::move(owner),
                                                   std::move(origin), std::move(message)});
    };
    for (const AssetDiagnostic& diagnostic : registry.diagnostics()) {
        appendDiagnostic(diagnosticSeverity(diagnostic), nameOf(diagnostic.code), diagnostic.path, {},
                         diagnostic.message);
    }
    for (const AssetDependencyDiagnostic& diagnostic : dependencyReport.diagnostics) {
        appendDiagnostic(severityOf(diagnostic.code), "DependencyDiagnostic", diagnostic.ownerPath,
                         diagnostic.origin, diagnostic.message);
    }

    const fs::path workspaceRoot = _options.workspaceRoot.empty()
                                       ? fs::current_path().lexically_normal()
                                       : fs::absolute(_options.workspaceRoot).lexically_normal();
    auto workspacePath = [&workspaceRoot](const fs::path& path) {
        std::error_code ec;
        const fs::path relative = fs::relative(path, workspaceRoot, ec);
        if (ec || relative.empty() || relative.begin()->string() == "..") {
            return path.generic_string();
        }
        return relative.generic_string();
    };

    auto rootNode = [&registry](const fs::path& path) -> std::optional<AssetNodeKey> {
        const std::string normalized = path.lexically_normal().string();
        if (const auto id = registry.uuidForPath(normalized)) {
            return AssetNodeKey::ofAsset(*id);
        }
        const std::string spelling = registry.canonicalSpellingForPath(normalized);
        if (spelling.empty()) {
            return std::nullopt;
        }
        return AssetNodeKey::ofPath(spelling);
    };

    std::set<std::string>         rootSeen;
    std::vector<AssetNodeKey>     rootNodes;
    auto addRoot = [&](const fs::path& path) {
        const fs::path normalized = path.lexically_normal();
        if (!rootSeen.insert(normalized.string()).second) return;
        const std::optional<AssetNodeKey> node = rootNode(normalized);
        if (!node.has_value()) return;
        rootNodes.push_back(*node);
        report.roots.push_back(FAssetDepsRoot{
            node->isAsset() ? std::string{} : node->path(),
            normalized.string(),
            workspacePath(normalized),
        });
    };

    if (!_options.defaultScene.empty()) {
        fs::path scene = _options.defaultScene;
        if (_options.defaultScene.find("://") != std::string::npos) {
            scene = mounts.vfs.translatePath(_options.defaultScene);
        }
        else if (!scene.is_absolute()) {
            scene = fs::path(_options.projectRoot.empty() ? _options.contentRoot : _options.projectRoot) / scene;
        }
        addRoot(scene);
    }

    std::error_code sceneError;
    for (fs::recursive_directory_iterator it(fs::path(_options.contentRoot),
                                             fs::directory_options::skip_permission_denied, sceneError),
         end;
         !sceneError && it != end; it.increment(sceneError)) {
        std::error_code entryError;
        if (!it->is_regular_file(entryError) || entryError) continue;
        const std::string relative = it->path().lexically_relative(_options.contentRoot).generic_string();
        const bool scriptRoot = relative.starts_with("Scripts/") || relative.starts_with("UI/");
        if (it->path().filename().string().ends_with(".scene.json") ||
            (scriptRoot && it->path().filename().string().ends_with(".lua"))) {
            addRoot(it->path());
        }
    }
    for (const std::string& extra : _options.extraRoots) {
        fs::path path = extra;
        if (extra.find("://") != std::string::npos) {
            path = mounts.vfs.translatePath(extra);
        }
        else if (!path.is_absolute()) {
            path = fs::path(_options.projectRoot.empty() ? _options.contentRoot : _options.projectRoot) / path;
        }
        if (!path.empty()) addRoot(path);
    }

    std::map<AssetId, FDerivedManifest> manifests;
    std::map<AssetId, FDerivedCurrent>  currents;
    auto productFor = [&](const AssetRecord& record) -> const FDerivedProduct* {
        if (record.packagedFormat == "builtin") return nullptr;
        const AssetId owner = record.ownerUuid.isNil() ? record.uuid : record.ownerUuid;
        auto it = manifests.find(owner);
        if (it == manifests.end()) {
            FDerivedCurrent current;
            FDerivedManifest manifest;
            std::string error;
            if (!derivedCache.loadCurrent(owner, current, error) ||
                !derivedCache.loadManifest(owner, current, manifest, error)) {
                it = manifests.emplace(owner, FDerivedManifest{}).first;
            }
            else {
                it = manifests.emplace(owner, std::move(manifest)).first;
                currents.emplace(owner, std::move(current));
            }
        }
        if (it == manifests.end()) return nullptr;
        const auto found = it->second.products.find(record.uuid.toString());
        return found == it->second.products.end() ? nullptr : &found->second;
    };

    const std::vector<AssetNodeKey> closure = index.closureOf(rootNodes);
    std::set<AssetNodeKey> emitted;
    for (const AssetNodeKey& node : closure) {
        if (!emitted.insert(node).second) continue;
        if (node.isAsset()) {
            const AssetRecord* record = registry.findByUuid(node.assetId());
            if (record == nullptr) {
                report.missing.push_back("asset:" + node.assetId().toString());
                continue;
            }
            const std::string canonical = registry.canonicalSpellingForPath(record->sourcePath);
            const FDerivedProduct* product = productFor(*record);
            std::string productPath = record->sourcePath;
            std::string format = record->hasSidecar ? "source-v1" : "native-v1";
            uint32_t entry = 0;
            if (record->packagedFormat == "builtin") {
                format = "builtin";
                productPath.clear();
            }
            else if (product != nullptr) {
                const AssetId owner = record->ownerUuid.isNil() ? record->uuid : record->ownerUuid;
                std::filesystem::path file;
                bool bSource = false;
                std::string error;
                if (derivedCache.productPath(owner, currents.at(owner), *product, file, bSource, error)) {
                    productPath = bSource ? record->sourcePath : file.string();
                }
                format = product->format;
                entry = static_cast<uint32_t>(std::max(0, product->entry));
            }

            std::error_code ec;
            // A child has no standalone source file; its packaged artifact is
            // the Derived product, so only top-level sources with a # suffix
            // skip this check.
            const bool exists = !productPath.empty() && fs::is_regular_file(productPath, ec);
            if (!exists && format != "builtin") {
                report.missing.push_back(productPath.empty() ? canonical : productPath);
            }
            report.assets.push_back(FAssetDepsAsset{
                record->uuid.toString(),
                record->type,
                format,
                record->sourcePath,
                productPath,
                canonical,
                workspacePath(productPath),
                entry,
            });
        }
        else {
            const std::string path = node.path();
            const fs::path translated = mounts.vfs.translatePath(path);
            if (translated.empty() || !fs::is_regular_file(translated)) {
                report.missing.push_back(path);
            }
            report.files.push_back(FAssetDepsFile{path, translated.string(), workspacePath(translated)});
        }
    }
    report.rootCount = rootNodes.size();
    return report;
}

FAssetTypeReport AssetOperations::assetTypes()
{
    FAssetTypeReport report;
    for (const AssetTypeDesc& desc : AssetTypeRegistry::get().types()) {
        // Builtin/virtual types have no packable suffix; their decoder is
        // registered in code, not in the package closure.
        if (desc.extensions.empty()) {
            continue;
        }
        // Packability is the type's own declaration, not a property the packer infers
        // from another registry. Authored documents (the runtime reads the bytes, and
        // the format's dependency producer proves the edge set) and import inputs (the
        // shipped form is the cooked product, so no producer can prove the input's
        // nested references) share the same suffix list shape but not the answer.
        const char* packingState = "needs_producer";
        switch (desc.packing) {
            case EAssetPacking::Shippable: packingState = "shippable"; break;
            case EAssetPacking::NeedsProducer: packingState = "needs_producer"; break;
            case EAssetPacking::Auto:
                packingState = desc.isDocument || AssetImporterRegistry::get().find(desc.name) != nullptr
                                   ? "shippable"
                                   : "needs_producer";
                break;
        }
        FAssetTypePacking packing;
        packing.name = desc.name;
        for (const std::string& extension : desc.extensions) {
            packing.suffixes.push_back(FAssetTypePackingSuffix{extension, packingState});
        }
        report.types.push_back(std::move(packing));
    }
    return report;
}

FAssetInspectReport AssetOperations::inspectAsset(const std::string& spelling)
{
    FAssetInspectReport report;
    report.spelling = spelling;

    const FMounts     mounts   = mountContent(_options);
    const std::string physical = resolveSpelling(mounts, spelling);
    std::error_code   ec;
    if (physical.empty() || !fs::exists(fs::path(physical), ec) || ec ||
        !fs::is_regular_file(fs::path(physical), ec)) {
        report.findings.push_back(makeFinding(
            EAssetFindingSeverity::Error, "AssetNotFound", spelling, {},
            "no file at '" + (physical.empty() ? spelling : physical) + "'"));
        return report;
    }
    report.bFound     = true;
    report.sourcePath = physical;
    ec.clear();
    report.sizeBytes = static_cast<uint64_t>(fs::file_size(fs::path(physical), ec));
    if (ec) {
        report.sizeBytes = 0;
    }

    // What the runtime type registry knows about the file: the packing answer
    // is the type's own declaration, computed exactly as `assetTypes` does.
    if (const std::optional<AssetTypeDesc> type = AssetTypeRegistry::get().findByPath(physical)) {
        report.typeName    = type->name;
        report.displayName = type->displayName;
        report.extensions  = type->extensions;
        switch (type->packing) {
            case EAssetPacking::Shippable: report.packing = "shippable"; break;
            case EAssetPacking::NeedsProducer: report.packing = "needs_producer"; break;
            case EAssetPacking::Auto:
                report.packing = type->isDocument || AssetImporterRegistry::get().find(type->name) != nullptr
                                     ? "shippable"
                                     : "needs_producer";
                break;
        }
    }

    // The sidecar is the asset's owned identity: type, uuid, import settings,
    // and the sub-resource labels the importer produced. Absent is not an
    // error here -- the file itself is still explained by what the registry says.
    if (AssetMeta::metaFileExists(physical)) {
        report.bHasSidecar = true;
        report.sidecarPath = AssetMeta::metaPathFor(physical);
        const AssetMeta meta = AssetMeta::loadFromFile(report.sidecarPath);
        report.sidecarType = meta.type;
        report.uuid        = meta.uuid.toString();
        report.settings    = meta.settings.is_object() ? meta.settings : nlohmann::json::object();
        report.bExternal   = meta.bOverride;
        for (const auto& [label, id] : meta.subassets) {
            report.subassets.push_back(FAssetInspectSubasset{label, id.toString()});
        }
        if (report.typeName.empty() && !meta.type.empty()) {
            report.typeName = meta.type; // registry miss: at least name what the sidecar says
        }
    }

    // The importer is keyed by the type the sidecar/importer records, not the
    // registry row name (an import source is registered under "ModelSource" but
    // its importer answers to "model"). Try the sidecar spelling first.
    const std::string importerKey = report.sidecarType.empty() ? report.typeName : report.sidecarType;
    if (const IAssetImporter* importer = AssetImporterRegistry::get().find(importerKey)) {
        report.importer = std::string(importer->typeName());
    }

    if (report.typeName.empty()) {
        report.findings.push_back(makeFinding(
            EAssetFindingSeverity::Warning, "UnregisteredType", spelling, {},
            "no registered asset type and no sidecar records one; only size is known"));
    }
    return report;
}

FAssetWriteReport AssetOperations::move(const std::string& sourceSpelling,
                                        const std::string& targetSpelling,
                                        bool               bApply)
{
    FAssetWriteReport report;
    report.sourceSpelling = sourceSpelling;
    report.targetSpelling = targetSpelling;
    report.bDryRun        = !bApply;

    const FMounts mounts      = mountContent(_options);
    report.contentRoot        = mounts.projectRoot.empty() ? _options.contentRoot : mounts.projectRoot;
    const bool bEngineContent = isEngineContentRoot(_options);

    FWritePath source;
    FWritePath target;
    if (const auto flaw = validateWriteSpelling(mounts, sourceSpelling, false, bEngineContent, source);
        flaw.has_value()) {
        report.findings.push_back(*flaw);
        return report;
    }
    if (const auto flaw = validateWriteSpelling(mounts, targetSpelling, true, bEngineContent, target);
        flaw.has_value()) {
        report.findings.push_back(*flaw);
        return report;
    }
    report.sourcePath = source.physical;
    report.targetPath = target.physical;

    FScanned before;
    scanContent(mounts, before);
    if (!before.bScanned) {
        report.findings.push_back(makeFinding(EAssetFindingSeverity::Error, "ContentRootMissing", _options.contentRoot, {}, "content root is not a readable directory"));
        return report;
    }

    const AssetRecord* sourceRecord = before.registry.findByPath(source.physical);
    if (sourceRecord == nullptr) {
        report.findings.push_back(makeFinding(EAssetFindingSeverity::Error, "SourceNotAnAsset", sourceSpelling, {}, "source is not a registered asset in this content root"));
        return report;
    }
    report.sourceAssetCount = 1;
    report.referencers      = describeReferencers(before, sourceRecord->uuid);

    const std::optional<AssetTypeDesc> targetType =
        AssetTypeRegistry::get().findByPath(target.physical);
    if (!targetType.has_value()) {
        report.findings.push_back(makeFinding(EAssetFindingSeverity::Error,
                                              "InvalidTargetExtension",
                                              targetSpelling,
                                              {},
                                              "target extension is not a registered asset type"));
        return report;
    }
    if (!sourceRecord->type.empty() && targetType->name != sourceRecord->type) {
        report.findings.push_back(makeFinding(EAssetFindingSeverity::Error,
                                              "KindMismatch",
                                              targetSpelling,
                                              {},
                                              "target type '" + targetType->name + "' does not match source type '" +
                                                  sourceRecord->type + "'"));
        return report;
    }

    const std::string sourceSidecar = source.physical + std::string(kToolSidecarSuffix);
    const std::string targetSidecar = target.physical + std::string(kToolSidecarSuffix);
    const bool        bHasSidecar   = std::filesystem::exists(sourceSidecar);
    if (std::filesystem::exists(target.physical)) {
        report.findings.push_back(makeFinding(EAssetFindingSeverity::Error,
                                              "TargetExists",
                                              targetSpelling,
                                              {},
                                              "target already exists on disk"));
        return report;
    }
    if (std::filesystem::exists(targetSidecar)) {
        report.findings.push_back(makeFinding(EAssetFindingSeverity::Error,
                                              "TargetExists",
                                              targetSpelling,
                                              {},
                                              "target sidecar already exists on disk"));
        return report;
    }

    report.steps.push_back("move " + source.physical + " -> " + target.physical);
    if (bHasSidecar) {
        report.steps.push_back("move " + sourceSidecar + " -> " + targetSidecar);
    }
    if (!bApply) {
        return report;
    }

    const FWriteAuthority authority = inspectWriteAuthority(_options, report.contentRoot);
    if (authority.bBlocked) {
        applyAuthorityFailure(authority, report.contentRoot, report);
        return report;
    }
    Os::ProcessLock writeLock;
    if (!acquireWriteLock(report.contentRoot, writeLock, report)) {
        return report;
    }

    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(target.physical).parent_path(), ec);
    if (ec) {
        report.findings.push_back(makeFinding(EAssetFindingSeverity::Error, "WriteFailed", targetSpelling, {}, "cannot create target directory: " + ec.message()));
        return report;
    }

    std::filesystem::rename(source.physical, target.physical, ec);
    if (ec) {
        report.findings.push_back(makeFinding(EAssetFindingSeverity::Error, "WriteFailed", sourceSpelling, {}, "cannot move source: " + ec.message()));
        return report;
    }
    if (bHasSidecar) {
        std::filesystem::rename(sourceSidecar, targetSidecar, ec);
        if (ec) {
            std::error_code rollbackEc;
            std::filesystem::rename(target.physical, source.physical, rollbackEc);
            report.findings.push_back(makeFinding(EAssetFindingSeverity::Error, "WriteFailed", sourceSpelling, {}, "cannot move sidecar: " + ec.message() + (rollbackEc ? "; rollback also failed" : "; source rolled back")));
            return report;
        }
    }
    report.bApplied = true;

    FScanned after;
    scanContent(mounts, after);
    const std::vector<FAssetNodeDescription> afterReferencers = describeReferencers(after, sourceRecord->uuid);
    for (const FAssetNodeDescription& reference : report.referencers) {
        if (!containsNode(afterReferencers, reference.nodeKey)) {
            report.pathReferencers.push_back(reference);
            report.findings.push_back(makeFinding(EAssetFindingSeverity::Warning,
                                                  "PathReferenceBroken",
                                                  reference.nodeKey,
                                                  {},
                                                  "path-string referencer no longer resolves to the moved asset; its "
                                                  "declaration now points at the old spelling"));
        }
    }
    appendScanFindings(after, report.findings);
    if (after.registry.findByUuid(sourceRecord->uuid) == nullptr) {
        report.findings.push_back(makeFinding(EAssetFindingSeverity::Error, "MoveVerification", targetSpelling, {}, "moved asset is not registered at its target path"));
    }
    return report;
}

FAssetWriteReport AssetOperations::remove(const std::string& spelling, bool bForce)
{
    FAssetWriteReport report;
    report.sourceSpelling = spelling;
    report.bDryRun        = false;

    const FMounts mounts      = mountContent(_options);
    report.contentRoot        = mounts.projectRoot.empty() ? _options.contentRoot : mounts.projectRoot;
    const bool bEngineContent = isEngineContentRoot(_options);

    // External assets are represented by a project-owned .ya-meta sidecar; a
    // direct source-side write is not allowed for a read-only mount. Detect
    // that record before validateWriteSpelling() rejects the read-only source.
    FScanned externalScan;
    scanContent(mounts, externalScan);
    if (externalScan.bScanned) {
        const std::string queryPath = resolveSpelling(mounts, spelling);
        const AssetRecord* externalRecord = externalScan.registry.findByPath(queryPath);
        if (externalRecord == nullptr) {
            for (const AssetRecord& candidate : externalScan.registry.records()) {
                if (!candidate.sidecarPath.empty() && sameDiskPath(candidate.sidecarPath, queryPath)) {
                    externalRecord = &candidate;
                    break;
                }
            }
        }
        if (externalRecord != nullptr && externalRecord->bExternalMeta) {
            report.sourcePath      = externalRecord->sourcePath;
            report.sourceAssetCount = 1;
            report.referencers      = describeReferencers(externalScan, externalRecord->uuid);

            const FWriteAuthority authority = inspectWriteAuthority(_options, report.contentRoot);
            if (authority.bBlocked) {
                applyAuthorityFailure(authority, report.contentRoot, report);
                return report;
            }
            if (!bForce && !report.referencers.empty()) {
                report.bRefused = true;
                report.refusal  = "asset still has " + std::to_string(report.referencers.size()) +
                                 " referencer(s); pass --force to remove and report unresolved references";
                return report;
            }
            if (externalRecord->sidecarPath.empty()) {
                report.findings.push_back(makeFinding(EAssetFindingSeverity::Error, "SourceNotAnAsset", spelling, {},
                                                      "external asset has no project sidecar to remove"));
                return report;
            }
            Os::ProcessLock writeLock;
            if (!acquireWriteLock(report.contentRoot, writeLock, report)) {
                return report;
            }
            report.steps.push_back("unbind external asset; remove " + externalRecord->sidecarPath);
            std::error_code ec;
            std::filesystem::remove(externalRecord->sidecarPath, ec);
            if (ec) {
                report.findings.push_back(makeFinding(EAssetFindingSeverity::Error, "WriteFailed", spelling, {},
                                                      "cannot remove external sidecar: " + ec.message()));
                return report;
            }
            report.bApplied = true;
            for (const FAssetNodeDescription& reference : report.referencers) {
                report.findings.push_back(makeFinding(EAssetFindingSeverity::Warning,
                                                      "UnresolvedReference",
                                                      reference.nodeKey,
                                                      {},
                                                      "external asset was unbound; this referencer now points at a missing uuid"));
            }
            return report;
        }
    }

    FWritePath source;
    if (const auto flaw = validateWriteSpelling(mounts, spelling, false, bEngineContent, source);
        flaw.has_value()) {
        report.findings.push_back(*flaw);
        return report;
    }
    report.sourcePath = source.physical;

    FScanned before;
    scanContent(mounts, before);
    if (!before.bScanned) {
        report.findings.push_back(makeFinding(EAssetFindingSeverity::Error, "ContentRootMissing", _options.contentRoot, {}, "content root is not a readable directory"));
        return report;
    }
    const AssetRecord* sourceRecord = before.registry.findByPath(source.physical);
    if (sourceRecord == nullptr) {
        report.findings.push_back(makeFinding(EAssetFindingSeverity::Error, "SourceNotAnAsset", spelling, {}, "source is not a registered asset in this content root"));
        return report;
    }
    report.sourceAssetCount = 1;
    report.referencers      = describeReferencers(before, sourceRecord->uuid);

    const FWriteAuthority authority = inspectWriteAuthority(_options, report.contentRoot);
    if (authority.bBlocked) {
        applyAuthorityFailure(authority, report.contentRoot, report);
        return report;
    }

    if (!bForce && !report.referencers.empty()) {
        report.bRefused = true;
        report.refusal  = "asset still has " + std::to_string(report.referencers.size()) +
                         " referencer(s); pass --force to remove and report unresolved references";
        return report;
    }

    Os::ProcessLock writeLock;
    if (!acquireWriteLock(report.contentRoot, writeLock, report)) {
        return report;
    }

    const std::string sourceSidecar = source.physical + std::string(kToolSidecarSuffix);
    const bool        bHasSidecar   = std::filesystem::exists(sourceSidecar);
    report.steps.push_back("remove " + source.physical);
    if (bHasSidecar) {
        report.steps.push_back("remove " + sourceSidecar);
    }

    std::error_code             ec;
    const std::filesystem::path temporary =
        std::filesystem::path(source.physical).parent_path() /
        (std::filesystem::path(source.physical).filename().string() + ".ya-remove");
    std::filesystem::rename(source.physical, temporary, ec);
    if (ec) {
        report.findings.push_back(makeFinding(EAssetFindingSeverity::Error, "WriteFailed", spelling, {}, "cannot remove source: " + ec.message()));
        return report;
    }
    if (bHasSidecar) {
        std::filesystem::remove(sourceSidecar, ec);
        if (ec) {
            std::error_code rollbackEc;
            std::filesystem::rename(temporary, source.physical, rollbackEc);
            report.findings.push_back(makeFinding(EAssetFindingSeverity::Error, "WriteFailed", spelling, {}, "cannot remove sidecar: " + ec.message() + (rollbackEc ? "; rollback also failed" : "; source rolled back")));
            return report;
        }
    }
    std::filesystem::remove(temporary, ec);
    if (ec) {
        report.findings.push_back(makeFinding(EAssetFindingSeverity::Error, "WriteFailed", spelling, {}, "cannot finalize removal: " + ec.message()));
        return report;
    }
    report.bApplied = true;

    for (const FAssetNodeDescription& reference : report.referencers) {
        report.findings.push_back(makeFinding(EAssetFindingSeverity::Warning,
                                              "UnresolvedReference",
                                              reference.nodeKey,
                                              {},
                                              "asset was removed; this referencer now points at a missing uuid"));
    }
    return report;
}

FAssetWriteReport AssetOperations::relink(const std::string& sourceSpelling,
                                         const std::string& oldLabel,
                                         const std::string& newLabel)
{
    FAssetWriteReport report;
    report.sourceSpelling = sourceSpelling;
    report.targetSpelling = newLabel;
    report.bDryRun        = false;

    const FMounts mounts = mountContent(_options);
    report.contentRoot   = mounts.projectRoot.empty() ? _options.contentRoot : mounts.projectRoot;
    const std::string physical = resolveSpelling(mounts, sourceSpelling);
    FScanned          scan;
    scanContent(mounts, scan);
    const AssetRecord* source = scan.registry.findByPath(physical);
    if (source == nullptr) {
        report.findings.push_back(makeFinding(EAssetFindingSeverity::Error, "SourceNotAnAsset", sourceSpelling, {},
                                              "source is not a registered asset"));
        return report;
    }
    if (oldLabel.empty() || newLabel.empty() || oldLabel == newLabel) {
        report.findings.push_back(makeFinding(EAssetFindingSeverity::Error, "InvalidRelink", sourceSpelling, {},
                                              "old and new labels must be non-empty and different"));
        return report;
    }
    AssetMeta meta = source->meta;
    std::optional<AssetId> uuid;
    if (const auto it = meta.subassets.find(oldLabel); it != meta.subassets.end()) {
        uuid = it->second;
        meta.subassets.erase(it);
    }
    else if (const auto it = meta.retired.find(oldLabel); it != meta.retired.end()) {
        uuid = it->second;
        meta.retired.erase(it);
    }
    if (!uuid.has_value()) {
        report.findings.push_back(makeFinding(EAssetFindingSeverity::Error, "UnknownSubassetLabel", sourceSpelling,
                                              oldLabel, "label is not in subassets or retired"));
        return report;
    }
    if (meta.subassets.contains(newLabel)) {
        report.findings.push_back(makeFinding(EAssetFindingSeverity::Error, "LabelExists", sourceSpelling, newLabel,
                                              "target label already has an identity"));
        return report;
    }
    meta.subassets[newLabel] = *uuid;
    meta.saveToFile(source->sidecarPath);
    report.steps.push_back("relink " + oldLabel + " -> " + newLabel + " (" + uuid->toString() + ")");
    report.bApplied = true;
    return report;
}

FAssetWriteReport AssetOperations::extract(const std::string& sourceSpelling,
                                           const std::string& label,
                                           const std::string& targetSpelling)
{
    FAssetWriteReport report;
    report.sourceSpelling = sourceSpelling;
    report.targetSpelling = targetSpelling;
    report.bDryRun        = false;

    if (label.rfind("Material/", 0) != 0) {
        report.findings.push_back(makeFinding(EAssetFindingSeverity::Error, "InvalidExtractLabel", sourceSpelling,
                                              label, "v1 only extracts Material/<Name>"));
        return report;
    }
    const FMounts mounts = mountContent(_options);
    report.contentRoot   = mounts.projectRoot.empty() ? _options.contentRoot : mounts.projectRoot;
    const std::string physical = resolveSpelling(mounts, sourceSpelling);
    FScanned          scan;
    scanContent(mounts, scan);
    const AssetRecord* source = scan.registry.findByPath(physical);
    if (source == nullptr) {
        report.findings.push_back(makeFinding(EAssetFindingSeverity::Error, "SourceNotAnAsset", sourceSpelling, {},
                                              "source is not a registered asset"));
        return report;
    }
    DerivedCache cache(_options.derivedRoot.empty() ? DerivedCache::defaultRoot()
                                                   : std::filesystem::path(_options.derivedRoot));
    FDerivedCurrent current;
    FDerivedManifest manifest;
    std::string error;
    if (!cache.loadCurrent(source->uuid, current, error) || !cache.loadManifest(source->uuid, current, manifest, error)) {
        report.findings.push_back(makeFinding(EAssetFindingSeverity::Error, "NoDerivedProducts", sourceSpelling, {},
                                              "source has no current Derived generation"));
        return report;
    }
    const FDerivedProduct* product = nullptr;
    for (const auto& [uuid, candidate] : manifest.products) {
        if (candidate.label == label) product = &candidate;
    }
    if (product == nullptr) {
        report.findings.push_back(makeFinding(EAssetFindingSeverity::Error, "UnknownSubassetLabel", sourceSpelling,
                                              label, "Derived manifest has no such product"));
        return report;
    }
    fs::path productPath;
    bool     bSource = false;
    if (!cache.productPath(source->uuid, current, *product, productPath, bSource, error)) {
        report.findings.push_back(makeFinding(EAssetFindingSeverity::Error, "NoDerivedProducts", sourceSpelling, {},
                                              error));
        return report;
    }
    std::ifstream input(productPath);
    if (!input) {
        report.findings.push_back(makeFinding(EAssetFindingSeverity::Error, "NoDerivedProducts", sourceSpelling, {},
                                              "cannot read material product"));
        return report;
    }
    nlohmann::json json;
    input >> json;
    FMaterialDocument document;
    if (!parseMaterialDocumentJson(json, document, error)) {
        report.findings.push_back(makeFinding(EAssetFindingSeverity::Error, "InvalidMaterialProduct", sourceSpelling,
                                              label, error));
        return report;
    }
    const AssetId extracted = AssetId::generate();
    document.header.uuid = extracted;
    const fs::path target = mounts.vfs.translatePath(mounts.vfs.resolveSpelling(targetSpelling).path);
    if (target.empty()) {
        report.findings.push_back(makeFinding(EAssetFindingSeverity::Error, "InvalidTarget", targetSpelling, {},
                                              "target spelling does not resolve to a file"));
        return report;
    }
    if (fs::exists(target)) {
        report.findings.push_back(makeFinding(EAssetFindingSeverity::Error, "TargetExists", targetSpelling, {},
                                              "target already exists on disk"));
        return report;
    }
    std::error_code ec;
    fs::create_directories(target.parent_path(), ec);
    std::ofstream output(target);
    if (!output) {
        report.findings.push_back(makeFinding(EAssetFindingSeverity::Error, "WriteFailed", targetSpelling, {},
                                              "cannot create target file"));
        return report;
    }
    output << serializeMaterialDocumentJson(document).dump(2) << '\n';
    output.close();

    AssetMeta meta = source->meta;
    meta.remap[label] = {extracted, targetSpelling};
    meta.saveToFile(source->sidecarPath);
    report.targetPath = target.generic_string();
    report.steps.push_back("extract " + label + " -> " + targetSpelling + " (" + extracted.toString() + ")");
    report.steps.push_back("remap " + label + " -> " + extracted.toString());
    report.bApplied = true;
    return report;
}

} // namespace ya
