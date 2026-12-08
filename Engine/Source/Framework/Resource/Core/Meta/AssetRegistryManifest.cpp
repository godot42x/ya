#include "Resource/Core/Meta/AssetRegistry.h"

#include "Core/Common/JsonDocument.h"
#include "Core/Os/File.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <filesystem>
#include <string_view>
#include <vector>

namespace ya
{
namespace
{
bool isLowerHex(char ch)
{
    return (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f');
}

bool isHex64(std::string_view text)
{
    return text.size() == 64 && std::all_of(text.begin(), text.end(), isLowerHex);
}

bool within(const std::filesystem::path& root, const std::filesystem::path& candidate)
{
    const std::filesystem::path relative = candidate.lexically_relative(root);
    if (relative.empty()) {
        return candidate == root;
    }
    const auto first = relative.begin();
    return first == relative.end() || *first != "..";
}

bool validateManifestFile(const std::string& file, std::string& error)
{
    if (file.empty() || file.find('\\') != std::string::npos) {
        error = "manifest file must use '/' and be non-empty";
        return false;
    }
    const std::filesystem::path path(file);
    if (path.is_absolute() || file.find("..") != std::string::npos) {
        error = "manifest file '" + file + "' escapes the package";
        return false;
    }
    if (path.lexically_normal().generic_string() != file) {
        error = "manifest file '" + file + "' is not lexically normalized";
        return false;
    }
    std::vector<std::string> parts;
    for (const auto& part : path) {
        parts.push_back(part.string());
    }
    if (parts.size() != 3 || parts[0] != "Assets") {
        error = "manifest file '" + file + "' must be Assets/<xx>/<sha256><ext>";
        return false;
    }
    const std::string name = path.filename().string();
    const std::size_t dot  = name.find('.');
    const std::string hash = name.substr(0, dot);
    if (!isHex64(hash)) {
        error = "manifest file '" + file + "' has no 64-hex SHA-256 name";
        return false;
    }
    if (parts[1] != hash.substr(0, 2)) {
        error = "manifest file '" + file + "' directory does not match its SHA-256 prefix";
        return false;
    }
    return true;
}

bool onlyFields(const nlohmann::json& object, std::initializer_list<std::string_view> allowed, std::string& error)
{
    if (!object.is_object()) {
        error = "expected a JSON object";
        return false;
    }
    for (auto it = object.begin(); it != object.end(); ++it) {
        bool known = false;
        for (const std::string_view field : allowed) {
            if (it.key() == field) {
                known = true;
                break;
            }
        }
        if (!known) {
            error = "unknown field '" + it.key() + "'";
            return false;
        }
    }
    return true;
}
} // namespace

bool AssetRegistry::loadFromManifest(const std::string& manifestPath, const std::string& packageRoot, std::string& error)
{
    error.clear();
    std::string text;
    std::string readError;
    if (Os::readFile(manifestPath, text, readError) != Os::EFileReadResult::Read) {
        error = "cannot read manifest: " + readError;
        return false;
    }
    nlohmann::json document;
    std::string parseError;
    if (!parseJsonDocument(text, document, parseError)) {
        error = "manifest JSON invalid: " + parseError;
        return false;
    }
    if (!onlyFields(document, {"type", "version", "assets"}, error)) {
        return false;
    }
    const auto type = document.find("type");
    if (type == document.end() || !type->is_string() || type->get<std::string>() != "package-assets") {
        error = "manifest type must be 'package-assets'";
        return false;
    }
    const auto version = document.find("version");
    if (version == document.end() || !version->is_number_integer() || version->get<int64_t>() != 1) {
        error = "manifest version must be integer 1";
        return false;
    }
    const auto assets = document.find("assets");
    if (assets == document.end() || !assets->is_object()) {
        error = "manifest assets must be an object";
        return false;
    }

    clear();
    _bPackaged = true;
    const std::filesystem::path root = std::filesystem::path(packageRoot).lexically_normal();

    for (auto asset = assets->begin(); asset != assets->end(); ++asset) {
        AssetId uuid;
        std::string uuidError;
        if (!AssetId::parse(asset.key(), uuid, uuidError)) {
            error = "manifest asset key '" + asset.key() + "' is not a UUID: " + uuidError;
            return false;
        }
        if (!onlyFields(asset.value(), {"kind", "format", "file", "path", "entry"}, error)) {
            error = "manifest asset '" + asset.key() + "': " + error;
            return false;
        }
        const auto kind = asset.value().find("kind");
        const auto format = asset.value().find("format");
        const auto file = asset.value().find("file");
        if (kind == asset.value().end() || !kind->is_string() || kind->get<std::string>().empty() ||
            format == asset.value().end() || !format->is_string() || format->get<std::string>().empty() ||
            file == asset.value().end() || !file->is_string() || file->get<std::string>().empty()) {
            error = "manifest asset '" + asset.key() + "' needs string kind/format/file";
            return false;
        }
        std::string fileShapeError;
        if (!validateManifestFile(file->get<std::string>(), fileShapeError)) {
            error = "manifest asset '" + asset.key() + "': " + fileShapeError;
            return false;
        }
        const std::filesystem::path physical = (root / file->get<std::string>()).lexically_normal();
        std::error_code ec;
        if (!within(root, physical) || !std::filesystem::is_regular_file(physical, ec) || ec) {
            error = "manifest asset '" + asset.key() + "' file is missing or outside the package: " +
                    file->get<std::string>();
            return false;
        }
        AssetRecord record;
        record.uuid           = uuid;
        record.type           = kind->get<std::string>();
        record.sourcePath     = normalizeAssetPathKey(physical.generic_string());
        record.hasSource      = true;
        record.packagedFormat = format->get<std::string>();
        record.meta.type      = record.type;
        record.meta.uuid      = uuid;
        record.meta.version   = 1;
        const auto entry = asset.value().find("entry");
        if (entry != asset.value().end()) {
            if (!entry->is_number_unsigned()) {
                error = "manifest asset '" + asset.key() + "' entry must be an unsigned integer";
                return false;
            }
            record.packagedEntry = entry->get<uint32_t>();
        }

        const std::size_t index = _records.size();
        _records.push_back(std::move(record));
        _uuidToIndex.emplace(uuid, index);
        const auto pathIt = asset.value().find("path");
        if (pathIt != asset.value().end()) {
            if (!pathIt->is_string() || pathIt->get<std::string>().empty() ||
                pathIt->get<std::string>().find("://") == std::string::npos) {
                error = "manifest asset '" + asset.key() + "' path must be a mount spelling";
                return false;
            }
            if (!_pathToIndex.emplace(normalizeAssetPathKey(pathIt->get<std::string>()), index).second) {
                error = "manifest path '" + pathIt->get<std::string>() + "' maps to more than one asset";
                return false;
            }
        }
        // Several child assets (Mesh/Skin/Animation) share one physical .glb;
        // their entries distinguish the products, so the file itself cannot be
        // unique. Keep the first mapping for path lookups and never reject the
        // package for a shared artifact.
        _pathToIndex.emplace(normalizeAssetPathKey(physical.generic_string()), index);
    }
    appendBuiltinMeshes();
    return true;
}

} // namespace ya
