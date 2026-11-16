#pragma once

#include "Core/Api.h"
#include "Scene/Serialization/PrefabInstance.h"

#include <cstdint>
#include <string>
#include <string_view>

namespace ya
{

struct EditorLayer;
struct Entity;

/// Instantiates the .prefab.json at `utf8Path` under the selected node (or the
/// scene root) and selects the new instance root.
YA_GAME_EDITOR_API bool instantiatePrefabAsset(EditorLayer& layer, std::string utf8Path);

/// Records one explicit override from the current component value. Only the
/// top-level reflected field is stored; nested property edits refresh the whole
/// top-level value.
YA_GAME_EDITOR_API bool recordPrefabOverride(Entity& entity, std::string_view componentName,
                                             std::string_view fieldName);

/// Reverts one override and immediately re-expands its instance.
YA_GAME_EDITOR_API bool revertPrefabOverride(EditorLayer& layer, Entity& entity,
                                             std::string_view componentName, std::string_view fieldName);

/// Captures an entity subtree as a new .prefab.json asset.
YA_GAME_EDITOR_API bool saveEntitySubtreeAsPrefab(Entity& root, std::string_view assetPath,
                                                  std::string& error);

} // namespace ya
