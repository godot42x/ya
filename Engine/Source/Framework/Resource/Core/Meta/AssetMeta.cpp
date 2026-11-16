#include "Resource/Core/Meta/AssetMeta.h"

#include "Core/Common/JsonDocument.h"
#include "Core/Os/File.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <iomanip>
#include <initializer_list>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>

namespace ya
{

namespace
{
bool onlyKnownFields(const nlohmann::json& object, std::initializer_list<std::string_view> allowed,
                     std::string_view label, std::string& error)
{
    if (!object.is_object()) {
        error = std::string(label) + " must be a JSON object";
        return false;
    }
    for (auto it = object.begin(); it != object.end(); ++it) {
        bool known = false;
        for (std::string_view field : allowed) {
            if (it.key() == field) {
                known = true;
                break;
            }
        }
        if (!known) {
            error = std::string(label) + ": unknown field '" + it.key() + "'";
            return false;
        }
    }
    return true;
}

bool readString(const nlohmann::json& object, const char* key, std::string& out, std::string& error)
{
    const auto it = object.find(key);
    if (it == object.end() || !it->is_string()) {
        error = "field '" + std::string(key) + "' must be a string";
        return false;
    }
    out = it->get<std::string>();
    return true;
}

bool readOptionalString(const nlohmann::json& object, const char* key, std::string& out, std::string& error)
{
    const auto it = object.find(key);
    if (it == object.end()) return true;
    if (!it->is_string()) {
        error = "field '" + std::string(key) + "' must be a string";
        return false;
    }
    out = it->get<std::string>();
    return true;
}
} // namespace

size_t AssetMeta::settingsHash() const
{
    // nlohmann orders object keys, so identical settings dump identically.
    const std::string canonical = settings.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
    return std::hash<std::string>{}(canonical);
}

std::string AssetMeta::stableHash(const AssetMeta& meta)
{
    const std::string canonical = meta.toJson().dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
    uint64_t          hash      = 1469598103934665603ull;
    for (const unsigned char byte : canonical) {
        hash ^= static_cast<uint64_t>(byte);
        hash *= 1099511628211ull;
    }
    std::ostringstream text;
    text << std::hex << std::nouppercase << std::setw(16) << std::setfill('0') << hash;
    return text.str();
}

// ── Strict codec ────────────────────────────────────────────────────────────

bool AssetMeta::decode(const nlohmann::json& document, AssetMeta& out, std::string& error)
{
    error.clear();
    if (!onlyKnownFields(document,
                        {"type", "version", "uuid", "settings", "subassets", "retired", "remap", "basedOn",
                         "overrides"},
                        "asset meta", error)) {
        return false;
    }

    AssetMeta  meta;
    const bool bOverride = document.contains("basedOn") || document.contains("overrides");
    meta.bOverride       = bOverride;

    if (!readString(document, "type", meta.type, error)) return false;
    if (meta.type.empty()) {
        error = "field 'type' must not be empty";
        return false;
    }

    const auto version = document.find("version");
    if (version == document.end()) {
        error = "missing field 'version'";
        return false;
    }
    if (!version->is_number_integer()) {
        error = "field 'version' must be an integer";
        return false;
    }
    if (version->get<int64_t>() != static_cast<int64_t>(kSchemaVersion)) {
        error = "unsupported asset meta version " + version->dump() + " (expected " +
                std::to_string(kSchemaVersion) + ")";
        return false;
    }
    meta.version = kSchemaVersion;

    std::string uuidText;
    if (!readString(document, "uuid", uuidText, error)) return false;
    if (!AssetId::parse(uuidText, meta.uuid, error)) return false;

    const auto settingsIt = document.find("settings");
    if (bOverride) {
        if (!readString(document, "basedOn", meta.basedOn, error)) return false;
        if (meta.basedOn.empty()) {
            error = "field 'basedOn' must not be empty";
            return false;
        }
        const auto overridesIt = document.find("overrides");
        if (overridesIt == document.end() || !overridesIt->is_object()) {
            error = "field 'overrides' must be an object";
            return false;
        }
        meta.overrides = *overridesIt;
        if (settingsIt != document.end()) {
            if (!settingsIt->is_object()) {
                error = "field 'settings' must be an object";
                return false;
            }
            meta.settings = *settingsIt;
        }
    }
    else {
        if (settingsIt == document.end()) {
            error = "missing field 'settings'";
            return false;
        }
        if (!settingsIt->is_object()) {
            error = "field 'settings' must be an object";
            return false;
        }
        meta.settings = *settingsIt;
    }

    const auto subassetsIt = document.find("subassets");
    if (subassetsIt != document.end()) {
        if (!subassetsIt->is_array()) {
            error = "field 'subassets' must be an array";
            return false;
        }
        for (const auto& entry : *subassetsIt) {
            if (!onlyKnownFields(entry, {"id", "name", "type", "path"}, "subasset", error)) return false;
            Subasset subasset;
            if (!readString(entry, "id", subasset.id, error)) return false;
            if (subasset.id.empty()) {
                error = "subasset 'id' must not be empty";
                return false;
            }
            if (!readOptionalString(entry, "name", subasset.name, error)) return false;
            if (!readOptionalString(entry, "type", subasset.type, error)) return false;
            if (!readOptionalString(entry, "path", subasset.path, error)) return false;
            meta.subassets.push_back(std::move(subasset));
        }
    }

    const auto retiredIt = document.find("retired");
    if (retiredIt != document.end()) {
        if (!retiredIt->is_array()) {
            error = "field 'retired' must be an array";
            return false;
        }
        for (const auto& entry : *retiredIt) {
            if (!onlyKnownFields(entry, {"id", "reason"}, "retired subasset", error)) return false;
            RetiredSubasset retired;
            if (!readString(entry, "id", retired.id, error)) return false;
            if (!readOptionalString(entry, "reason", retired.reason, error)) return false;
            meta.retired.push_back(std::move(retired));
        }
    }

    const auto remapIt = document.find("remap");
    if (remapIt != document.end()) {
        if (!remapIt->is_array()) {
            error = "field 'remap' must be an array";
            return false;
        }
        for (const auto& entry : *remapIt) {
            if (!onlyKnownFields(entry, {"from", "to"}, "remap", error)) return false;
            std::string fromText;
            std::string toText;
            if (!readString(entry, "from", fromText, error)) return false;
            if (!readString(entry, "to", toText, error)) return false;
            Remap remap;
            if (!AssetId::parse(fromText, remap.from, error)) return false;
            if (!AssetId::parse(toText, remap.to, error)) return false;
            meta.remap.push_back(std::move(remap));
        }
    }

    out = std::move(meta);
    return true;
}

bool AssetMeta::parse(std::string_view text, AssetMeta& out, std::string& error)
{
    nlohmann::json document;
    if (!parseJsonDocument(text, document, error)) return false;
    return decode(document, out, error);
}

nlohmann::json AssetMeta::toJson() const
{
    nlohmann::json j;
    j["type"]    = type;
    j["version"] = version;
    j["uuid"]    = uuid.toString();
    if (bOverride) {
        j["basedOn"]   = basedOn;
        j["overrides"] = overrides;
        if (!remap.empty()) {
            nlohmann::json array = nlohmann::json::array();
            for (const Remap& entry : remap) {
                array.push_back({{"from", entry.from.toString()}, {"to", entry.to.toString()}});
            }
            j["remap"] = std::move(array);
        }
        return j;
    }
    j["settings"] = settings;
    if (!subassets.empty()) {
        nlohmann::json array = nlohmann::json::array();
        for (const Subasset& subasset : subassets) {
            array.push_back({{"id", subasset.id}, {"name", subasset.name}, {"type", subasset.type},
                             {"path", subasset.path}});
        }
        j["subassets"] = std::move(array);
    }
    if (!retired.empty()) {
        nlohmann::json array = nlohmann::json::array();
        for (const RetiredSubasset& entry : retired) {
            array.push_back({{"id", entry.id}, {"reason", entry.reason}});
        }
        j["retired"] = std::move(array);
    }
    if (!remap.empty()) {
        nlohmann::json array = nlohmann::json::array();
        for (const Remap& entry : remap) {
            array.push_back({{"from", entry.from.toString()}, {"to", entry.to.toString()}});
        }
        j["remap"] = std::move(array);
    }
    return j;
}

// ── Disk I/O ────────────────────────────────────────────────────────────────

AssetMeta AssetMeta::loadFromFile(const std::string& metaPath)
{
    std::string       text;
    std::string       error;
    if (Os::readFile(metaPath, text, error) != Os::EFileReadResult::Read) {
        YA_CORE_WARN("AssetMeta: cannot read '{}': {}", metaPath, error);
        return {};
    }
    AssetMeta   meta;
    std::string parseError;
    if (!parse(text, meta, parseError)) {
        YA_CORE_ERROR("AssetMeta: invalid sidecar '{}': {}", metaPath, parseError);
        return {};
    }
    return meta;
}

void AssetMeta::saveToFile(const std::string& metaPath) const
{
    const std::filesystem::path path(metaPath);
    const std::filesystem::path parent = path.parent_path();
    if (!parent.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(parent, ec);
    }
    std::string text;
    std::string error;
    if (!writeJsonDocument(toJson(), text, error)) {
        YA_CORE_ERROR("AssetMeta: cannot serialize '{}': {}", metaPath, error);
        return;
    }
    std::string writeError;
    if (Os::writeFileAtomically(path, text, writeError) != Os::EFileWriteResult::Written) {
        YA_CORE_ERROR("AssetMeta: cannot save '{}': {}", metaPath, writeError);
        return;
    }
    YA_CORE_INFO("AssetMeta: saved '{}'", metaPath);
}

// ── Path helpers ────────────────────────────────────────────────────────────

std::string AssetMeta::metaPathFor(const std::string& assetPath) { return assetPath + ".ya-meta.json"; }

bool AssetMeta::metaFileExists(const std::string& assetPath)
{
    return std::filesystem::exists(metaPathFor(assetPath));
}

// ── Comparison ──────────────────────────────────────────────────────────────

bool AssetMeta::operator==(const AssetMeta& other) const
{
    if (type != other.type || version != other.version || uuid != other.uuid || settings != other.settings ||
        bOverride != other.bOverride || basedOn != other.basedOn || overrides != other.overrides) {
        return false;
    }
    if (subassets.size() != other.subassets.size() || retired.size() != other.retired.size() ||
        remap.size() != other.remap.size()) {
        return false;
    }
    for (std::size_t i = 0; i < subassets.size(); ++i) {
        const Subasset& a = subassets[i];
        const Subasset& b = other.subassets[i];
        if (a.id != b.id || a.name != b.name || a.type != b.type || a.path != b.path) return false;
    }
    for (std::size_t i = 0; i < retired.size(); ++i) {
        if (retired[i].id != other.retired[i].id || retired[i].reason != other.retired[i].reason) return false;
    }
    for (std::size_t i = 0; i < remap.size(); ++i) {
        if (remap[i].from != other.remap[i].from || remap[i].to != other.remap[i].to) return false;
    }
    return true;
}

} // namespace ya
