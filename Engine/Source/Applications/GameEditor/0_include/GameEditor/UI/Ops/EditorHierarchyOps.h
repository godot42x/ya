#pragma once

#include "Core/Api.h"
#include <cstdint>
#include <string>
#include <vector>

namespace ya
{

struct EditorLayer;
struct Entity;
struct Scene;
struct SelectionModel;

/// Stable retained hierarchy row id for scene entities (`e:<uuid>`).
[[nodiscard]] YA_GAME_EDITOR_API std::string editorHierarchyEntityIdKey(uint64_t uuid);

/// Parse `editorHierarchyEntityIdKey` ids; returns false for `ui:` and other keys.
[[nodiscard]] bool parseEditorHierarchyEntityIdKey(const std::string& id, uint64_t& outUuid);

/// True when the entity is a generated companion of a host component.
///
/// Companions (camera body, light icon) are built by `CompanionSpec::onCreate`
/// from their host and are skipped by the serializer, so they are addressable in
/// the Hierarchy but are not authored scene objects; authoring commands must
/// treat them separately.
[[nodiscard]] YA_GAME_EDITOR_API bool editorIsInstanceChild(const Entity* entity);

/// Resolve the host that generated `entity`'s companion.
///
/// Walks the Node parent chain past companion nodes and returns the first
/// non-companion ancestor, so selection lands on the object the author placed in
/// the scene rather than on one of its generated nodes. An entity that is not a
/// companion resolves to itself, as does an entity outside the Node hierarchy.
[[nodiscard]] YA_GAME_EDITOR_API Entity* editorResolveInstanceRoot(Scene& scene, Entity* entity);

/// True when there is a selection and every entity in it is a generated
/// companion. Authoring commands that cannot apply to companions use this to
/// present themselves as unavailable, while the command bodies stay the single
/// source of truth for the actual refusal.
[[nodiscard]] bool editorSelectionIsAllInstanceChildren(EditorLayer& layer);

/// One-line explanation of what the selected entity is, for the Inspector's
/// instance notice: empty when the selection has nothing companion-shaped to say
/// (a light, a camera, a plain empty).
///
/// The decision lives here with the other companion helpers because it must not
/// assume any particular component is present: an inline presence test used to
/// call `Entity::getComponent`, which asserts when the component is absent, so
/// selecting any other entity aborted the editor.
[[nodiscard]] YA_GAME_EDITOR_API std::string editorInstanceNotice(Scene& scene, Entity* entity);

/// Resolve inspector/hierarchy entities from the owner session's SelectionModel
/// when it has entity ids; otherwise fall back to Layer document selection.
[[nodiscard]] std::vector<Entity*> editorSelectionEntities(EditorLayer& layer,
                                                           const SelectionModel* selection);

/// Reorder a scene entity using retained `UITreeView` drop modes:
/// 0 = before, 1 = into, 2 = after. Returns the moved entity on success.
[[nodiscard]] YA_GAME_EDITOR_API Entity* moveEditorHierarchyEntity(Scene& scene,
                                                  const std::string& fromId,
                                                  const std::string& toId,
                                                  int dropMode);

} // namespace ya
