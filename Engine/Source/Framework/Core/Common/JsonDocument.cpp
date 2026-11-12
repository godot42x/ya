#include "Core/Common/JsonDocument.h"
#include "Core/Common/JsonFormat.h"

#include <exception>
#include <initializer_list>
#include <set>
#include <utility>
#include <vector>

namespace ya
{

bool parseJsonDocument(std::string_view text, nlohmann::json& out, std::string& error)
{
    error.clear();
    std::vector<std::set<std::string>> objectKeys;
    std::string duplicate;
    const auto checkKeys = [&](int, nlohmann::json::parse_event_t event, nlohmann::json& value) {
        using Event = nlohmann::json::parse_event_t;
        if (event == Event::object_start) {
            objectKeys.emplace_back();
        } else if (event == Event::key) {
            const auto& key = value.get_ref<const std::string&>();
            if (!objectKeys.back().insert(key).second && duplicate.empty()) {
                duplicate = "duplicate field '" + key + "'";
            }
        } else if (event == Event::object_end) {
            objectKeys.pop_back();
        }
        return true;
    };
    try {
        auto candidate = nlohmann::json::parse(text.begin(), text.end(), checkKeys);
        if (!duplicate.empty()) {
            error = std::move(duplicate);
            return false;
        }
        out = std::move(candidate);
        return true;
    } catch (const std::exception& exception) {
        error = "JSON parse error: " + std::string(exception.what());
    } catch (...) {
        error = "JSON parse error";
    }
    return false;
}

bool writeJsonDocument(const nlohmann::json& document, std::string& out, std::string& error)
{
    error.clear();
    try {
        std::string candidate = dumpJsonCompactLeaves(document);
        candidate.push_back('\n');
        out = std::move(candidate);
        return true;
    } catch (const std::exception& exception) {
        error = "JSON serialization failed: " + std::string(exception.what());
    } catch (...) {
        error = "JSON serialization failed";
    }
    return false;
}

namespace
{
bool allowOnlyJsonObjectFields(const nlohmann::json& object,
                               std::initializer_list<std::string_view> allowedFields,
                               std::string_view label, std::string& error)
{
    error.clear();
    if (!object.is_object()) {
        error = std::string(label) + ": expected a JSON object";
        return false;
    }
    for (auto it = object.begin(); it != object.end(); ++it) {
        bool known = false;
        for (std::string_view field : allowedFields) {
            if (std::string_view(it.key()) == field) {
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
} // namespace

bool readJsonEnvelope(const nlohmann::json& document, std::string_view expectedType,
                      uint32_t expectedVersion, nlohmann::json& settings, std::string& error)
{
    error.clear();
    if (!allowOnlyJsonObjectFields(document, {"type", "version", "settings"}, "document", error)) return false;
    const auto type = document.find("type");
    if (type == document.end() || !type->is_string()) { error = "missing string field 'type'"; return false; }
    if (type->get_ref<const std::string&>() != std::string(expectedType)) {
        error = "type must be '" + std::string(expectedType) + "' for this document";
        return false;
    }
    const auto version = document.find("version");
    if (version == document.end()) { error = "missing field 'version'"; return false; }
    if (!version->is_number_integer()) { error = "field 'version' must be an integer"; return false; }
    // Compare JSON numbers directly: converting to the requested width first
    // would accept a wrapped large version as the current version.
    if (*version != expectedVersion) { error = "unsupported schema version (expected " + std::to_string(expectedVersion) + ")"; return false; }
    const auto value = document.find("settings");
    if (value == document.end()) { error = "missing field 'settings'"; return false; }
    if (!value->is_object()) { error = "field 'settings' must be an object"; return false; }
    settings = *value;
    return true;
}

nlohmann::json makeJsonEnvelope(std::string_view type, uint32_t version, nlohmann::json settings)
{
    return {{"type", std::string(type)}, {"version", version}, {"settings", std::move(settings)}};
}

} // namespace ya
