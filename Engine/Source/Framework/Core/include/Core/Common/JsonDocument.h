#pragma once

#include "Core/Api.h"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <string>
#include <string_view>

namespace ya
{

/// Parses one JSON value. Duplicate object keys at any depth are errors.
/// Success clears `error`; failure preserves `out` and reports why.
/// This layer has no asset or reflection policy.
YA_CORE_API bool parseJsonDocument(std::string_view text, nlohmann::json& out, std::string& error);

/// Uses the shared document formatter. Success appends one trailing newline
/// and clears `error`; failure preserves `out`.
YA_CORE_API bool writeJsonDocument(const nlohmann::json& document, std::string& out, std::string& error);

/// Shared type/version/settings envelope. The caller supplies the expected
/// schema identity and interprets the settings object. All three fields are
/// required here. Success clears `error`; failure preserves `settings`.
YA_CORE_API bool readJsonEnvelope(const nlohmann::json& document, std::string_view expectedType,
                                  uint32_t expectedVersion, nlohmann::json& settings, std::string& error);
YA_CORE_API nlohmann::json makeJsonEnvelope(std::string_view type, uint32_t version, nlohmann::json settings);

} // namespace ya
