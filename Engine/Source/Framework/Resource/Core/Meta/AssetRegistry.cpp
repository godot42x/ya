#include "Resource/Core/Meta/AssetRegistry.h"

#include "Resource/Core/Meta/AssetMeta.h"
#include "Core/Os/File.h"

#include <algorithm>
#include <filesystem>
#include <string_view>
#include <utility>

namespace ya
{

namespace
{
constexpr std::string_view kSidecarSuffix = ".ya-meta.json";
} // namespace

std::string normalizeAssetPathKey(const std::string& path)
{
    return std::filesystem::path(path).lexically_normal().string();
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

bool AssetRegistry::scanRoots(const std::vector<std::string>& roots)
{
    clear();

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

std::optional<std::string> AssetRegistry::pathForUuid(const AssetId& uuid) const
{
    if (const AssetRecord* record = findByUuid(uuid)) {
        return record->sourcePath;
    }
    return std::nullopt;
}

} // namespace ya
