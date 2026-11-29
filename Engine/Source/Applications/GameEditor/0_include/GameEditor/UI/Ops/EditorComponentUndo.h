#pragma once

#include "Core/Api.h"
#include "Core/TypeIndex.h"

#include <functional>
#include <vector>

namespace ya
{

class UndoStack;
struct Entity;
struct Scene;

/// Fired after a component add/remove actually changed the scene, from the edit itself and from
/// every undo/redo replay. The editor supplies the indirection (mark dirty + refresh the tabs);
/// the undo command captures THIS, not a widget, because a command outlives the widget that
/// pushed it (the stack is document-scoped, the Inspector tab is not).
using FEditorComponentStructureChanged = std::function<void()>;

/// Remove `type` from every entity in `entities` that may lose it, as ONE undo step.
///
/// The component configuration is snapshotted through runtime reflection BEFORE it is destroyed,
/// and undo rebuilds the instance through the creation funnel and writes every reflected field
/// back. "Remove, then add an empty one back" is not undo: it silently drops the authored
/// configuration. Multi-select is one command because it is one user action.
///
/// Returns false when no entity was allowed to lose the component.
YA_GAME_EDITOR_API bool removeAuthoringComponentUndoable(Scene& scene,
                                      const std::vector<Entity*>& entities,
                                      type_index_t type,
                                      UndoStack* undo,
                                      FEditorComponentStructureChanged onChanged = {});

/// Add `type` to every entity in `entities` that may take it, as ONE undo step.
///
/// Undo removes exactly what this call created; redo rebuilds it from the configuration captured
/// right after creation (a component may initialise fields on creation, so redo cannot assume the
/// defaults it would get from a fresh construction). Selection and the Inspector expansion state
/// are not touched: an undo must not move the user's focus.
YA_GAME_EDITOR_API bool addAuthoringComponentUndoable(Scene& scene,
                                   const std::vector<Entity*>& entities,
                                   type_index_t type,
                                   UndoStack* undo,
                                   FEditorComponentStructureChanged onChanged = {});

} // namespace ya