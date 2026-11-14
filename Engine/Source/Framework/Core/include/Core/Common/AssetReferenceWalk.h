#pragma once

// ============================================================================
// Reflected reference walk: "which asset references does this serialized object
// declare", answered from the reflection registry alone.
//
// The walker reads the JSON a document already has, not a live object: no
// instance is constructed, no ref is bound, no resolver is consulted. Which
// fields are references is the reflection registry decision (isAssetRefType),
// never a key-name table: an unknown key is a diagnostic instead of a guess.
//
// It is the shared seam for every document whose serialized shape IS a reflected
// class (scene components, .yaanim.json, future .prefab.json): a format does not
// grow its own walker, and support for a new reflected container or base class
// lands here once.
// ============================================================================

#include "Core/Api.h"
#include "Core/Common/AssetDependencyProducer.h"
#include "Core/TypeIndex.h"

#include <nlohmann/json.hpp>

#include <string>
#include <string_view>
#include <vector>

namespace ya
{

struct AssetReferenceWalkResult
{
    std::vector<AssetEdgeDeclaration> references;
    // What could not be classified: an unregistered class, a JSON key the class
    // does not declare, an unbound container element type, a malformed reference.
    // A walk with issues is not complete coverage.
    std::vector<AssetDeclarationIssue> issues;
};

// Walks one serialized object of the reflected class `typeIndex`. `origin`
// prefixes every declaration and diagnostic (a field path such as
// "entities[0].components.Sprite2DComponent").
[[nodiscard]] YA_CORE_API AssetReferenceWalkResult walkReflectedAssetReferences(const nlohmann::json& object,
                                                                                type_index_t       typeIndex,
                                                                                std::string        origin);

// Same, by reflected class name. An unregistered name is a diagnostic.
[[nodiscard]] YA_CORE_API AssetReferenceWalkResult walkReflectedAssetReferences(const nlohmann::json& object,
                                                                                std::string_view   className,
                                                                                std::string        origin);

} // namespace ya
