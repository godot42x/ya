#include "Resource/Core/Meta/AssetRegistry.h"


#include "Core/System/VirtualFileSystem.h"

#include "Resource/Core/Meta/AssetMeta.h"
#include "Core/Os/File.h"
#include "Core/Common/AssetDocumentHeader.h"
#include "Core/Common/AssetTypeRegistry.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <string_view>
#include <utility>

namespace ya
{

namespace
{

// Component-wise containment, so `/a/b` contains `/a/b/c` but not `/a/bc`. The
// registry keeps this only for its scan-root fallback: the mount rule itself is
// the VFS's, and this registry never learns a mount name.
bool pathHasPrefix(const std::string& root, const std::string& path)
{
    namespace fs    = std::filesystem;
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

} // namespace

namespace
{
constexpr std::string_view kSidecarSuffix = ".ya-meta.json";
} // namespace

// One key per file: the mount table hands out canonical paths (`/private/var/...`),
// while a scan walks the root it was given (`/var/...`), so both sides resolve
// through the same normalizer instead of comparing raw strings.
std::string normalizeAssetPathKey(const std::string& path)
{
    namespace fs    = std::filesystem;
    std::error_code ec;
    const fs::path  canonical = fs::weakly_canonical(fs::path(path), ec);
    return (ec ? fs::path(path) : canonical).lexically_normal().string();
}

void AssetRegistry::clear()
{
    _records.clear();
    _uuidToIndex.clear();
    _pathToIndex.clear();
    _diagnostics.clear();
}

void AssetRegistry::addDiagnostic(EAssetDiagnosticCode code, std::string message, const AssetId& uuid, std::string path)
{
    _diagnostics.push_back(AssetDiagnostic{code, std::move(message), uuid, std::move(path)});
}

bool AssetRegistry::ingestSidecar(const std::string& sidecarPath, const std::string& sourcePath)
{
    std::string text;
    std::string readError;
    if (Os::readFile(sidecarPath, text, readError) != Os::EFileReadResult::Read) {
        addDiagnostic(EAssetDiagnosticCode::InvalidSidecar, "cannot read sidecar: " + readError, AssetId{}, sidecarPath);
        return false;
    }

    AssetMeta meta;
    std::string parseError;
    if (!AssetMeta::parse(text, meta, parseError)) {
        addDiagnostic(EAssetDiagnosticCode::InvalidSidecar, "invalid sidecar: " + parseError, AssetId{}, sidecarPath);
        return false;
    }
    const std::string key = normalizeAssetPathKey(sourcePath);
    if (const auto dup = _uuidToIndex.find(meta.uuid); dup != _uuidToIndex.end()) {
        addDiagnostic(EAssetDiagnosticCode::DuplicateUuid,
                      "uuid also declared by '" + _records[dup->second].sourcePath + "'", meta.uuid, key);
        return false;
    }

    AssetRecord record;
    record.uuid       = meta.uuid;
    record.type       = meta.type;
    record.sourcePath = key;
    record.hasSidecar = true;

    std::error_code ec;
    record.hasSource = std::filesystem::is_regular_file(sourcePath, ec);

    _records.push_back(std::move(record));
    const size_t index = _records.size() - 1;
    _uuidToIndex.emplace(meta.uuid, index);
    _pathToIndex.emplace(key, index);

    if (!_records[index].hasSource) {
        addDiagnostic(EAssetDiagnosticCode::SidecarWithoutSource, "sidecar has no source file", meta.uuid, key);
    }
    return true;
}

bool AssetRegistry::ingestDocument(const std::string& documentPath, const AssetTypeDesc& type)
{
    std::string text;
    std::string readError;
    if (Os::readFile(documentPath, text, readError) != Os::EFileReadResult::Read) {
        addDiagnostic(EAssetDiagnosticCode::InvalidNativeDocument, "cannot read native document: " + readError, AssetId{},
                      documentPath);
        return false;
    }

    nlohmann::json         document;
    AssetDocumentHeader    header;
    std::string            parseError;
    if (!parseAssetDocumentHeader(text, type.name, type.documentVersion, document, header, parseError)) {
        addDiagnostic(EAssetDiagnosticCode::InvalidNativeDocument, parseError, AssetId{}, documentPath);
        return false;
    }

    const std::string key = normalizeAssetPathKey(documentPath);
    if (const auto dup = _uuidToIndex.find(header.uuid); dup != _uuidToIndex.end()) {
        addDiagnostic(EAssetDiagnosticCode::DuplicateUuid,
                      "uuid also declared by '" + _records[dup->second].sourcePath + "'", header.uuid, key);
        return false;
    }

    AssetRecord record;
    record.uuid       = header.uuid;
    record.type       = type.name;
    record.sourcePath = key;
    record.hasSidecar = false;
    record.hasSource  = true;

    _records.push_back(std::move(record));
    const size_t index = _records.size() - 1;
    _uuidToIndex.emplace(header.uuid, index);
    _pathToIndex.emplace(key, index);
    return true;
}

bool AssetRegistry::scanRoots(const std::vector<std::string>& roots)
{
    clear();
    _roots = roots;

    std::vector<AssetTypeDesc> documentTypes;
    for (const AssetTypeDesc& type : AssetTypeRegistry::get().types()) {
        if (type.isDocument && !type.extensions.empty()) {
            documentTypes.push_back(type);
        }
    }

    namespace fs = std::filesystem;
    for (const std::string& root : roots) {
        std::error_code ec;
        if (!fs::is_directory(root, ec)) {
            if (ec) {
                return false;
            }
            continue; // non-existent root contributes nothing
        }

        fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec);
        if (ec) {
            return false;
        }
        const fs::recursive_directory_iterator end;
        for (; it != end; it.increment(ec)) {
            if (ec) {
                ec.clear();
                continue;
            }
            std::error_code entryError;
            if (!it->is_regular_file(entryError)) {
                continue;
            }
            const std::string sidecarPath = it->path().string();

            bool isDocument = false;
            for (const AssetTypeDesc& type : documentTypes) {
                for (const std::string& extension : type.extensions) {
                    if (assetPathHasExtension(sidecarPath, extension)) {
                        ingestDocument(sidecarPath, type);
                        isDocument = true;
                        break;
                    }
                }
                if (isDocument) {
                    break;
                }
            }
            if (isDocument) {
                continue;
            }

            if (sidecarPath.size() <= kSidecarSuffix.size()) {
                continue;
            }
            if (sidecarPath.compare(sidecarPath.size() - kSidecarSuffix.size(), kSidecarSuffix.size(), kSidecarSuffix) !=
                0) {
                continue;
            }
            const std::string sourcePath = sidecarPath.substr(0, sidecarPath.size() - kSidecarSuffix.size());
            ingestSidecar(sidecarPath, sourcePath);
        }
    }
    return true;
}

bool AssetRegistry::ensureSidecarFor(const std::string& sourcePath, std::string& error)
{
    const std::string key = normalizeAssetPathKey(sourcePath);
    if (findByPath(key) != nullptr) {
        return true; // already registered
    }
    if (AssetMeta::metaFileExists(sourcePath)) {
        return ingestSidecar(AssetMeta::metaPathFor(sourcePath), sourcePath);
    }

    const auto desc = AssetTypeRegistry::get().findByPath(key);
    if (!desc.has_value()) {
        error = "no registered asset type for '" + key + "'";
        return false;
    }
    if (desc->isDocument) {
        error = "'" + key + "' is a native document and carries its own uuid; no sidecar is created";
        return false;
    }

    std::string type = desc->name;
    std::transform(type.begin(), type.end(), type.begin(),
                   [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });

    AssetMeta meta;
    meta.type = std::move(type);
    meta.uuid = AssetId::generate();
    meta.saveToFile(AssetMeta::metaPathFor(sourcePath));

    return ingestSidecar(AssetMeta::metaPathFor(sourcePath), sourcePath);
}

const AssetRecord* AssetRegistry::findByUuid(const AssetId& uuid) const
{
    const auto it = _uuidToIndex.find(uuid);
    return it == _uuidToIndex.end() ? nullptr : &_records[it->second];
}

const AssetRecord* AssetRegistry::findByPath(const std::string& path) const
{
    const auto it = _pathToIndex.find(normalizeAssetPathKey(path));
    return it == _pathToIndex.end() ? nullptr : &_records[it->second];
}

std::optional<AssetId> AssetRegistry::uuidForPath(const std::string& path) const
{
    if (const AssetRecord* record = findByPath(path)) {
        return record->uuid;
    }
    return std::nullopt;
}

void AssetRegistry::setMountTable(const ::VirtualFileSystem* mountTable)
{
    _mountTable = mountTable;
}

std::string AssetRegistry::canonicalSpellingForPath(const std::string& path) const
{
    if (_mountTable == nullptr) {
        return path;
    }

    // The VFS owns the table, so it owns the canonical form: the deepest mount that
    // contains the file, with `order` breaking a tie. Nothing here re-derives it.
    return _mountTable == nullptr ? path : _mountTable->toVfsPath(path);
}
AssetRegistry::FDeclaredSpelling AssetRegistry::resolveDeclaredSpelling(const std::string& spelling) const
{
    FDeclaredSpelling resolved;
    if (_mountTable == nullptr) {
        resolved.canonicalSpelling = spelling;
        return resolved;
    }

    const ya::FSpellingResolution report = _mountTable->resolveSpelling(spelling);
    if (report.issue == ya::ESpellingIssue::MissingMount || report.issue == ya::ESpellingIssue::OutsideMount) {
        // No usable file behind the spelling: the scan reports it as unresolved rather than
        // inventing a path (an out-of-root spelling is as unusable as a nameless one).
        resolved.bMissingMount = true;
        return resolved;
    }
    if (report.issue == ya::ESpellingIssue::Malformed) {
        resolved.correctedSpelling = report.corrected;
        return resolved;
    }
    resolved.canonicalSpelling = report.canonical;

    // The mount table owns the spelling -> file step; this registry only owns
    // file -> uuid. The translated path is keyed the way the scan keyed it.
    namespace fs = std::filesystem;
    const fs::path translated = _mountTable->translatePath(resolved.canonicalSpelling);
    if (translated.empty()) {
        return resolved;
    }
    const std::string projected = translated.lexically_normal().string();
    if (const std::optional<AssetId> direct = uuidForPath(projected)) {
        resolved.uuid = direct;
        return resolved;
    }
    for (const std::string& root : _roots) {
        if (!pathHasPrefix(root, projected)) {
            continue;
        }
        std::error_code ec;
        const fs::path  relative = fs::relative(projected, fs::path(root), ec);
        if (ec) {
            continue;
        }
        if (const std::optional<AssetId> found = uuidForPath((fs::path(root) / relative).lexically_normal().string())) {
            resolved.uuid = found;
            return resolved;
        }
    }
    return resolved;
}

std::optional<std::string> AssetRegistry::pathForUuid(const AssetId& uuid) const
{
    if (const AssetRecord* record = findByUuid(uuid)) {
        return record->sourcePath;
    }
    return std::nullopt;
}

} // namespace ya
