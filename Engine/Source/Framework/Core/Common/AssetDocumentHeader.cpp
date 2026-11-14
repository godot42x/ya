#include "Core/Common/AssetDocumentHeader.h"

#include "Core/Common/JsonDocument.h"

namespace ya
{

bool parseAssetDocumentHeader(std::string_view text, std::string_view expectedType, uint32_t expectedVersion,
                              nlohmann::json& outDocument, AssetDocumentHeader& out, std::string& error)
{
    nlohmann::json document;
    if (!parseJsonDocument(text, document, error)) {
        return false;
    }
    if (!document.is_object()) {
        error = "native document root must be an object";
        return false;
    }

    const auto typeIt = document.find("type");
    if (typeIt == document.end() || !typeIt->is_string()) {
        error = "native document is missing string field 'type'";
        return false;
    }
    if (typeIt->get<std::string>() != expectedType) {
        error = "native document type is '" + typeIt->get<std::string>() + "', expected '" + std::string(expectedType) + "'";
        return false;
    }

    const auto versionIt = document.find("version");
    if (versionIt == document.end() || !versionIt->is_number_integer()) {
        error = "native document is missing integer field 'version'";
        return false;
    }
    if (versionIt->get<int64_t>() != static_cast<int64_t>(expectedVersion)) {
        error = "native document version is " + std::to_string(versionIt->get<int64_t>()) + ", expected " +
                std::to_string(expectedVersion);
        return false;
    }

    const auto uuidIt = document.find("uuid");
    if (uuidIt == document.end() || !uuidIt->is_string()) {
        error = "native document is missing string field 'uuid'";
        return false;
    }
    AssetId uuid;
    std::string uuidError;
    if (!AssetId::parse(uuidIt->get<std::string>(), uuid, uuidError)) {
        error = "invalid native document uuid: " + uuidError;
        return false;
    }

    out.type    = typeIt->get<std::string>();
    out.version = expectedVersion;
    out.uuid    = uuid;
    outDocument = std::move(document);
    return true;
}

void applyAssetDocumentHeader(nlohmann::json& document, std::string_view type, uint32_t version, const AssetId& uuid)
{
    document["type"]    = std::string(type);
    document["version"] = version;
    document["uuid"]    = uuid.toString();
}

} // namespace ya
