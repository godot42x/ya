#pragma once

#include "GUI/Widgets/Controls/Menu.h"

#include <functional>
#include <memory>
#include <string>

namespace ya
{

class ActionMap;
class UndoStack;
struct EditorLayer;
struct EditorUIDesignerSession;

/// Rebuild-period editor ActionMap catalog. Surface calls this once after
/// constructing a fresh ActionMap; menus and toolbar then execute by id.
void registerEditorActions(ActionMap& actions,
                           EditorLayer& layer,
                           UndoStack& undo,
                           std::function<void()> openSceneSaveAs,
                           std::function<void()> openEditorSettings);

/// The UI Designer page's own actions. Ids are page-agnostic verbs
/// (edit.undo, selection.delete, ...): shortcuts and the Edit menu resolve them
/// on the active page's root, so a UI edit never reaches the Level document.
void registerUIDesignerActions(ActionMap& actions, EditorUIDesignerSession& designer);

/// A menu row that executes `id` through `actions`, resolved at invocation.
///
/// Label / shortcut / enabled are still read from the map when the row is
/// built: that snapshot is what the row displays, and the menu is rebuilt on
/// every open. Only the execute path is late-bound. `UIMenu::FItem::fromAction`
/// freezes an `ActionMap&` into the row, which holds only while the row cannot
/// outlive the map -- an editor row can (see actionMapHandle()), and the UI
/// framework has no way to notice a dead reference. A row whose map is already
/// gone when it is built renders disabled; one whose map dies later no-ops on
/// click instead of calling into freed memory.
[[nodiscard]] UIMenu::FItem makeEditorActionItem(std::weak_ptr<ActionMap> actions, std::string id);

} // namespace ya
