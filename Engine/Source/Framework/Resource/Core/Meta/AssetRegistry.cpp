#include "Resource/Core/Meta/AssetRegistry.h"


#include "Core/System/Path.h"
#include "Core/System/VirtualFileSystem.h"

#include "Resource/Core/Mesh/BuiltinMeshAssets.h"
#include "Resource/Core/Meta/AssetMeta.h"
#include "Core/Os/File.h"
#include "Core/Common/AssetDocumentHeader.h"
#include "Core/Common/AssetTypeRegistry.h"
#include "Core/Common/JsonDocument.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <string_view>
#include <utility>

namespace ya
{

namespace
{

// Returns true when any segment below root is not a cross-platform safe name.
bool pathHasPortableIssue(const std::filesystem::path& path, const std::filesystem::path& root)
{
    const std::filesystem::path relative = path.lexically_relative(root);
    if (relative.empty()) {
        return false;
    }
    for (const std::filesystem::path& part : relative) {
        const std::string segment = part.generic_string();
        if (!segment.empty() && !isPortablePathSegment(segment)) {
            return true;
        }
    }
    return false;
}

bool absolutePathHasPortableIssue(const std::string& path)
{
    const std::filesystem::path value(path);
    const std::filesystem::path relative = value.lexically_relative(value.root_path());
    for (const std::filesystem::path& part : relative) {
        const std::string segment = part.generic_string();
        if (!segment.empty() && !isPortablePathSegment(segment)) {
            return true;
        }
    }
    return false;
}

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

nlohmann::json mergeJson(const nlohmann::json& base, const nlohmann::json& overrides)
{
    if (!base.is_object() || !overrides.is_object()) {
        return overrides;
    }
    nlohmann::json result = base;
    for (const auto& [key, value] : overrides.items()) {
        const auto existing = result.find(key);
        if (existing != result.end() && existing->is_object() && value.is_object()) {
            *existing = mergeJson(*existing, value);
        }
        else {
            result[key] = value;
        }
    }
    return result;
}

bool readStrictMeta(const std::string& path, AssetMeta& out, std::string& error)
{
    std::string text;
    if (Os::readFile(path, text, error) != Os::EFileReadResult::Read) {
        return false;
    }
    return AssetMeta::parse(text, out, error);
}

std::string subassetTypeForLabel(const std::string& label, const std::string& parentType)
{
    if (label == "Prefab") return "prefab";
    if (label.rfind("Material/", 0) == 0) return "material";
    if (label.rfind("Mesh/", 0) == 0) return "Mesh";
    if (label.rfind("Texture/", 0) == 0) return "Texture";
    if (label.rfind("Skin/", 0) == 0) return "Skin";
    if (label.rfind("Animation/", 0) == 0) return "Animation";
    return parentType;
}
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
    _bPackaged = false;
}

void AssetRegistry::addDiagnostic(EAssetDiagnosticCode code, std::string message, const AssetId& uuid, std::string path)
{
    _diagnostics.push_back(AssetDiagnostic{code, std::move(message), uuid, std::move(path)});
}

void AssetRegistry::registerSubassets(const AssetRecord& parent)
{
    // Appending invalidates a reference into _records, so own the parent data.
    const AssetRecord owner = parent;
    for (const auto& [label, childUuid] : owner.meta.subassets) {
        if (childUuid.isNil() || label.empty()) {
            addDiagnostic(EAssetDiagnosticCode::InvalidSidecar, "subasset has an empty label or uuid", owner.uuid,
                          owner.sidecarPath);
            continue;
        }
        AssetRecord child;
        child.uuid         = childUuid;
        child.type         = subassetTypeForLabel(label, owner.type);
        child.sourcePath   = owner.sourcePath + "#" + label;
        child.sidecarPath  = owner.sidecarPath;
        child.hasSidecar   = owner.hasSidecar;
        child.hasSource    = false;
        child.bExternalMeta = owner.bExternalMeta;
        child.ownerUuid    = owner.uuid;
        child.subassetLabel = label;
        child.meta.type    = child.type;
        child.meta.uuid    = child.uuid;
        child.meta.version = owner.meta.version;

        if (const auto existing = _uuidToIndex.find(childUuid); existing != _uuidToIndex.end()) {
            AssetRecord& current = _records[existing->second];
            if (current.ownerUuid == owner.uuid && current.subassetLabel == label) {
                // External overrides can change the parent's effective metadata;
                // refresh the derived child in place instead of keeping stale
                // type or path fields from the first ingestion.
                _pathToIndex.erase(current.sourcePath);
                current.type          = child.type;
                current.sourcePath    = child.sourcePath;
                current.sidecarPath   = child.sidecarPath;
                current.hasSidecar    = child.hasSidecar;
                current.bExternalMeta = child.bExternalMeta;
                current.meta.type     = child.type;
                current.meta.uuid     = child.uuid;
                current.meta.version  = child.meta.version;
                _pathToIndex.emplace(normalizeAssetPathKey(current.sourcePath), existing->second);
                continue;
            }
            addDiagnostic(EAssetDiagnosticCode::DuplicateUuid,
                          "subasset uuid also declared by '" + current.sourcePath + "'", childUuid,
                          child.sourcePath);
            continue;
        }
        const std::string key = normalizeAssetPathKey(child.sourcePath);
        _records.push_back(std::move(child));
        const std::size_t index = _records.size() - 1;
        _uuidToIndex.emplace(childUuid, index);
        _pathToIndex.emplace(key, index);
    }
}

bool AssetRegistry::ingestSidecar(const std::string& sidecarPath, const std::string& sourcePath, bool bExternal)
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
    record.uuid         = meta.uuid;
    record.type         = meta.type;
    record.sourcePath   = key;
    record.sidecarPath  = sidecarPath;
    record.hasSidecar   = true;
    record.bExternalMeta = bExternal;
    record.meta         = meta;

    std::error_code ec;
    record.hasSource = std::filesystem::is_regular_file(sourcePath, ec);

    _records.push_back(std::move(record));
    const size_t index = _records.size() - 1;
    _uuidToIndex.emplace(meta.uuid, index);
    _pathToIndex.emplace(key, index);
    registerSubassets(_records[index]);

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
    record.meta.type  = type.name;
    record.meta.uuid  = header.uuid;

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
            const std::string normalized   = it->path().lexically_normal().generic_string();
            if (pathHasPortableIssue(it->path(), root)) {
                addDiagnostic(EAssetDiagnosticCode::InvalidAssetPath,
                              "asset path contains a Windows-invalid character: " + normalized, AssetId{},
                              sidecarPath);
                continue;
            }
            if (normalized.find("/.ya-meta/") != std::string::npos) {
                continue;
            }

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

void AssetRegistry::appendBuiltinMeshes()
{
    for (const FBuiltinMeshAsset& builtin : kBuiltinMeshAssets) {
        AssetId uuid;
        std::string parseError;
        if (!AssetId::parse(builtin.uuid, uuid, parseError)) {
            addDiagnostic(EAssetDiagnosticCode::InvalidSidecar, parseError, AssetId{}, {});
            continue;
        }
        if (_uuidToIndex.contains(uuid)) {
            continue;
        }
        AssetRecord record;
        record.uuid           = uuid;
        record.type           = "Mesh";
        record.sourcePath     = builtinMeshHint(builtin.geometry);
        record.packagedFormat = "builtin";
        record.hasSidecar     = false;
        record.hasSource      = false;
        record.meta.type      = record.type;
        record.meta.uuid      = record.uuid;
        record.meta.version   = 1;
        const std::string hint = record.sourcePath;
        _records.push_back(std::move(record));
        const std::size_t index = _records.size() - 1;
        _uuidToIndex.emplace(uuid, index);
        _pathToIndex.emplace(normalizeAssetPathKey(hint), index);
    }
}

bool AssetRegistry::scanProject(const ::VirtualFileSystem& vfs)
{
    namespace fs = std::filesystem;
    if (vfs.isPackaged()) {
        const fs::path manifest = vfs.getPackageRoot() / "Assets" / "manifest.json";
        std::error_code ec;
        if (fs::is_regular_file(manifest, ec) && !ec) {
            std::string error;
            if (loadFromManifest(manifest.string(), vfs.getPackageRoot().string(), error)) {
                return true;
            }
            addDiagnostic(EAssetDiagnosticCode::InvalidNativeDocument, error, AssetId{}, manifest.string());
            return false;
        }
    }
    std::vector<std::string> roots;
    if (const ya::FMountPoint* projectContent = vfs.getMountPoint(ya::kProjectContentMountName)) {
        std::error_code ec;
        if (fs::is_directory(projectContent->root, ec) && !ec) {
            roots.push_back(projectContent->root.string());
        }
    }
    if (const ya::FMountPoint* engine = vfs.getMountPoint(ya::kEngineMountName)) {
        const fs::path engineContent = (engine->root / "Content").lexically_normal();
        std::error_code ec;
        if (fs::is_directory(engineContent, ec) && !ec &&
            std::find(roots.begin(), roots.end(), engineContent.string()) == roots.end()) {
            roots.push_back(engineContent.string());
        }
    }
    if (roots.empty()) {
        if (const ya::FMountPoint* project = vfs.getMountPoint(ya::kProjectMountName)) {
            std::error_code ec;
            if (fs::is_directory(project->root, ec) && !ec) {
                roots.push_back(project->root.string());
            }
        }
    }
    if (!scanRoots(roots)) {
        return false;
    }
    appendBuiltinMeshes();
    _mountTable = &vfs;

    if (vfs.getMountPoint(ya::kProjectMountName) == nullptr) {
        return true;
    }
    const fs::path externalRoot = vfs.translatePath(ya::FPaths::ProjectDir().child(".ya-meta"));
    if (externalRoot.empty()) {
        return true;
    }
    std::error_code ec;
    if (!fs::is_directory(externalRoot, ec) || ec) {
        return true;
    }

    fs::recursive_directory_iterator it(externalRoot, fs::directory_options::skip_permission_denied, ec);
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
        if (sidecarPath.size() <= kSidecarSuffix.size() ||
            sidecarPath.compare(sidecarPath.size() - kSidecarSuffix.size(), kSidecarSuffix.size(), kSidecarSuffix) != 0) {
            continue;
        }
        const fs::path relative = fs::relative(it->path(), externalRoot, ec);
        if (ec || relative.empty()) {
            continue;
        }
        if (pathHasPortableIssue(it->path(), externalRoot)) {
            addDiagnostic(EAssetDiagnosticCode::InvalidAssetPath,
                          "external sidecar path contains a Windows-invalid character: " + relative.generic_string(),
                          AssetId{}, sidecarPath);
            continue;
        }
        auto component = relative.begin();
        if (component == relative.end()) {
            continue;
        }
        const std::string mountName = component->string();
        ++component;
        fs::path tail;
        for (; component != relative.end(); ++component) {
            tail /= *component;
        }
        std::string tailText = tail.generic_string();
        if (tailText.size() <= kSidecarSuffix.size() ||
            tailText.compare(tailText.size() - kSidecarSuffix.size(), kSidecarSuffix.size(), kSidecarSuffix) != 0) {
            continue;
        }
        tailText.resize(tailText.size() - kSidecarSuffix.size());

        ya::FPath sourcePath;
        try {
            sourcePath = ya::FPath(ya::FName(mountName), tailText);
        }
        catch (const std::invalid_argument&) {
            addDiagnostic(EAssetDiagnosticCode::InvalidSidecar,
                          "external meta path is outside its mount", AssetId{}, sidecarPath);
            continue;
        }
        const ya::FMountPoint* mount = vfs.getMountPoint(std::string_view(mountName));
        if (mount == nullptr) {
            addDiagnostic(EAssetDiagnosticCode::InvalidSidecar,
                          "external meta names an unregistered mount '" + mountName + "'", AssetId{}, sidecarPath);
            continue;
        }
        if (!mount->readOnly) {
            addDiagnostic(EAssetDiagnosticCode::InvalidSidecar,
                          "external meta targets writable mount '" + mountName +
                              "'; own content assets use source-side sidecars",
                          AssetId{}, sidecarPath);
            continue;
        }
        const fs::path source = vfs.translatePath(sourcePath);
        if (source.empty()) {
            addDiagnostic(EAssetDiagnosticCode::InvalidSidecar,
                          "external meta source is outside mount '" + mountName + "'", AssetId{}, sidecarPath);
            continue;
        }
        ingestExternalSidecar(sidecarPath, source.string(), vfs);
    }
    return true;
}

bool AssetRegistry::ingestExternalSidecar(const std::string& sidecarPath, const std::string& sourcePath,
                                          const ::VirtualFileSystem& vfs)
{
    (void)vfs;
    AssetMeta external;
    std::string error;
    if (!readStrictMeta(sidecarPath, external, error)) {
        addDiagnostic(EAssetDiagnosticCode::InvalidSidecar, "invalid external sidecar: " + error, AssetId{},
                      sidecarPath);
        return false;
    }

    const std::string key = normalizeAssetPathKey(sourcePath);
    const bool        hasSource = std::filesystem::is_regular_file(sourcePath);
    const bool        hasUpstream = AssetMeta::metaFileExists(key);

    if (!external.bOverride) {
        if (hasUpstream) {
            addDiagnostic(EAssetDiagnosticCode::InvalidSidecar,
                          "external identity sidecar targets a source that already has an upstream sidecar",
                          external.uuid, sidecarPath);
            return false;
        }
        return ingestSidecar(sidecarPath, key, true);
    }

    if (!hasUpstream) {
        addDiagnostic(EAssetDiagnosticCode::InvalidSidecar,
                      "external override sidecar has no upstream source-sidecar", external.uuid, sidecarPath);
        return false;
    }

    AssetMeta upstream;
    if (!readStrictMeta(AssetMeta::metaPathFor(key), upstream, error)) {
        addDiagnostic(EAssetDiagnosticCode::InvalidSidecar, "invalid upstream sidecar: " + error, external.uuid,
                      AssetMeta::metaPathFor(key));
        return false;
    }
    if (upstream.uuid != external.uuid) {
        addDiagnostic(EAssetDiagnosticCode::ConflictingExternalUuid,
                      "external override uuid does not match upstream authoritative uuid", external.uuid, sidecarPath);
        return false;
    }
    const std::string expected = AssetMeta::stableHash(upstream);
    if (expected != external.basedOn) {
        addDiagnostic(EAssetDiagnosticCode::UpstreamChanged,
                      "upstream sidecar changed (basedOn " + external.basedOn + ", now " + expected + ")",
                      external.uuid, sidecarPath);
    }

    AssetMeta effective = upstream;
    effective.settings  = mergeJson(upstream.settings, external.overrides);
    if (!external.remap.empty()) {
        effective.remap = external.remap;
    }

    const auto existingPath = _pathToIndex.find(key);
    if (existingPath != _pathToIndex.end()) {
        AssetRecord& record = _records[existingPath->second];
        record.sidecarPath  = sidecarPath;
        record.bExternalMeta = true;
        record.meta         = std::move(effective);
        record.type         = upstream.type;
        registerSubassets(record);
        return true;
    }
    if (const auto duplicate = _uuidToIndex.find(upstream.uuid); duplicate != _uuidToIndex.end()) {
        addDiagnostic(EAssetDiagnosticCode::DuplicateUuid,
                      "uuid also declared by '" + _records[duplicate->second].sourcePath + "'", upstream.uuid, key);
        return false;
    }

    AssetRecord record;
    record.uuid          = upstream.uuid;
    record.type          = upstream.type;
    record.sourcePath    = key;
    record.sidecarPath   = sidecarPath;
    record.hasSidecar    = true;
    record.hasSource     = hasSource;
    record.bExternalMeta = true;
    record.meta          = std::move(effective);
    _records.push_back(std::move(record));
    const size_t index = _records.size() - 1;
    _uuidToIndex.emplace(_records[index].uuid, index);
    _pathToIndex.emplace(key, index);
    registerSubassets(_records[index]);
    if (!_records[index].hasSource) {
        addDiagnostic(EAssetDiagnosticCode::SidecarWithoutSource, "external sidecar has no source file",
                      _records[index].uuid, key);
    }
    return true;
}

std::optional<std::string> AssetRegistry::externalMetaPathFor(const std::string& sourcePath, std::string& error) const
{
    error.clear();
    if (_mountTable == nullptr) {
        return std::nullopt;
    }
    const std::string spelling = _mountTable->toVfsPath(sourcePath);
    const ya::FPathParseResult parsed = ya::FPath::parse(spelling);
    if (parsed.issue != ya::EPathIssue::None) {
        return std::nullopt;
    }
    const ya::FMountPoint* mount = _mountTable->getMountPoint(parsed.path.mount);
    if (mount == nullptr || !mount->readOnly) {
        return std::nullopt;
    }
    if (_mountTable->getMountPoint(ya::kProjectMountName) == nullptr) {
        error = "external source has no writable project mount for .ya-meta";
        return std::nullopt;
    }
    const std::filesystem::path externalRoot =
        _mountTable->translatePath(ya::FPaths::ProjectDir().child(".ya-meta"));
    if (externalRoot.empty()) {
        error = "cannot translate Project://.ya-meta";
        return std::nullopt;
    }
    const std::filesystem::path target =
        externalRoot / parsed.path.mount.toString() / parsed.path.relative;
    return target.string() + std::string(kSidecarSuffix);
}

bool AssetRegistry::ensureSidecarFor(const std::string& sourcePath, std::string& error)
{
    if (absolutePathHasPortableIssue(sourcePath)) {
        error = "source path contains a Windows-invalid character: '" + sourcePath + "'";
        return false;
    }
    const std::string key = normalizeAssetPathKey(sourcePath);
    if (findByPath(key) != nullptr) {
        return true; // already registered
    }
    if (AssetMeta::metaFileExists(sourcePath)) {
        return ingestSidecar(AssetMeta::metaPathFor(sourcePath), key);
    }

    std::string externalError;
    const std::optional<std::string> externalPath = externalMetaPathFor(key, externalError);
    if (!externalError.empty()) {
        error = externalError;
        return false;
    }
    if (externalPath.has_value()) {
        std::error_code ec;
        if (std::filesystem::exists(*externalPath, ec) && !ec) {
            return ingestSidecar(*externalPath, key, true);
        }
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
    // ModelRef lists several formats, but only glTF has an importer today.
    // A distinct sidecar type keeps .obj/.fbx for the P7 Assimp importer instead
    // of failing them through the glTF parser.
    const std::string extension = std::filesystem::path(key).extension().string();
    if (extension == ".gltf" || extension == ".glb") {
        type = "gltf";
    }

    AssetMeta meta;
    meta.type = std::move(type);
    meta.uuid = AssetId::generate();
    const std::string targetSidecar = externalPath.has_value() ? *externalPath : AssetMeta::metaPathFor(key);
    meta.saveToFile(targetSidecar);

    return ingestSidecar(targetSidecar, key, externalPath.has_value());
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
    resolved.canonicalSpelling = report.path.toString();

    // The mount table owns the spelling -> file step; this registry only owns
    // file -> uuid. The translated path is keyed the way the scan keyed it.
    namespace fs = std::filesystem;
    const fs::path translated = _mountTable->translatePath(report.path);
    if (translated.empty()) {
        return resolved;
    }
    const std::string projected = translated.lexically_normal().string();
    resolved.physicalPath       = projected;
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
        if (!record->subassetLabel.empty()) {
            std::string basePath = record->sourcePath;
            const std::string suffix = "#" + record->subassetLabel;
            if (basePath.size() >= suffix.size() &&
                basePath.compare(basePath.size() - suffix.size(), suffix.size(), suffix) == 0) {
                basePath.resize(basePath.size() - suffix.size());
            }
            const std::string base = canonicalSpellingForPath(basePath);
            return base + "#" + record->subassetLabel;
        }
        return record->sourcePath;
    }
    return std::nullopt;
}

} // namespace ya
