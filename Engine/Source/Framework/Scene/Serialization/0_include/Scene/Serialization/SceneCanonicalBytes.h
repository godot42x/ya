#pragma once

#include "Core/Api.h"

#include <nlohmann/json.hpp>

#include <string>

namespace ya
{

/// Canonical bytes for a scene document: deserialize -> serialize -> normalize paths -> compact dump. This is the
/// single definition of "canonical scene bytes": the resave baseline only hashes it, and the resave tool's write
/// path serializes through the same function. Nothing else may grow a parallel copy.
[[nodiscard]] YA_SCENE_SERIALIZATION_API std::string sceneDocumentToCanonicalBytes(const nlohmann::json& document);

/// Canonical bytes for a scene file on disk: read -> parse -> sceneDocumentToCanonicalBytes. Read-only; this is the
/// validation entry point.
[[nodiscard]] YA_SCENE_SERIALIZATION_API std::string serializeSceneToCanonicalBytes(const std::string& path);

} // namespace ya
