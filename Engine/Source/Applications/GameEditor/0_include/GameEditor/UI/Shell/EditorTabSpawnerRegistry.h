#pragma once

#include "Core/Api.h"
#include "GameEditor/UI/Shell/EditorRootSession.h"

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ya
{

struct App;
struct EditorLayer;
struct EditorDocumentRegistry;
struct IEditorViewportHostSink;
struct IRenderSurfaceContext;
struct SelectionModel;
struct UIElement;
struct FDockContext;
class UndoStack;
class ActionMap;
struct WidgetTree;
class EditorTabSpawnerRegistry;

/// Inputs a tab factory may consume. selection / actions / undo / viewportHost
/// come from the owner editor session. `app` and `presentSurface` are the
/// window session's process/present handles and may be null. spawn() only
/// constructs UI content; it does not hold EditorSurface, own the tree, or tick.
struct FEditorTabSpawnContext
{
    EditorWindowId   windowId = kDefaultEditorWindowId;
    EEditorTabScope  scope    = EEditorTabScope::WindowRootEditor;
    std::optional<EditorRootId> ownerEditorId;
    std::string      documentKey;
    EEditorTabPlacement    placement    = EEditorTabPlacement::WindowRootDock;
    EEditorTabDetachPolicy detachPolicy = EEditorTabDetachPolicy::IndependentWindow;

    WidgetTree*              tree         = nullptr;
    EditorLayer*             layer        = nullptr;
    SelectionModel*          selection    = nullptr;
    /// Handle, not a pointer: a spawned tab outlives the window session that
    /// owns the command table (a torn-off tab is hosted by the coordinator
    /// tree, which the editor window can be reclaimed under). Consumers resolve
    /// it per use and degrade to a no-op when the session is gone.
    std::weak_ptr<ActionMap>  actions;
    UndoStack*               undo         = nullptr;
    IEditorViewportHostSink* viewportHost = nullptr;
    EditorTabSpawnerRegistry* spawners      = nullptr;
    EditorDocumentRegistry*   documents     = nullptr;
    std::shared_ptr<FDockContext> nestedDock;
    App*                       app            = nullptr;
    IRenderSurfaceContext*     presentSurface = nullptr;
    std::function<EditorRootSession*(EditorRootId)> rootFor;
    EditorRootSession*         ownerRoot      = nullptr;
    /// Pixel floor for the split edge that contains the spawned tab. Does not
    /// rewrite ratio. No-op when the tab is not under a split. Valid only from
    /// onSpawnComplete.
    std::function<void(float)> setMinExtent;
    /// Logical-point floor for both axes. Each axis is raised on the nearest
    /// ancestor split of that orientation. A non-positive component leaves
    /// that axis alone. Valid only from onSpawnComplete.
    std::function<void(float width, float height)> setMinSize;
};

struct FEditorTabSpawner
{
    std::string            tabId;
    std::string            title;
    /// Localization key for the tab title. Empty falls back to `title` as the
    /// key (short labels like "Viewport" are their own key); a longer display
    /// string uses a dotted key with `title` as the fallback source. The
    /// editor binds the translated value reactively, so a language switch
    /// updates the tab strip without rebuilding the dock.
    std::string            titleKey;
    std::string            toolsMenuLabel;
    EEditorTabScope        scope          = EEditorTabScope::WindowRootEditor;
    EditorRootId           ownerEditorId  = kInvalidEditorRootId;
    std::string            documentKey;
    EEditorTabPlacement    placement      = EEditorTabPlacement::WindowRootDock;
    EEditorTabDetachPolicy detachPolicy   = EEditorTabDetachPolicy::IndependentWindow;
    std::function<std::shared_ptr<UIElement>(FEditorTabSpawnContext&)> spawn;
    /// Optional spawn-completion hook for tab-specific initialization. The hook runs
    /// after the factory returns and after the widget is registered in Dock.
    std::function<void(FEditorTabSpawnContext&, UIElement&)> onSpawnComplete;

    [[nodiscard]] FEditorTabOwnership ownership() const
    {
        return {.scope = scope, .ownerEditorId = ownerEditorId};
    }
};

/// Register-only table of single-instance editor tab spawners.
/// Invoke/activate lives on EditorSurface; this object does not own widgets
/// or tree lifecycle.
class YA_GAME_EDITOR_API EditorTabSpawnerRegistry
{
  public:
    void add(FEditorTabSpawner spawner);
    [[nodiscard]] const FEditorTabSpawner* find(std::string_view tabId) const;
    [[nodiscard]] const std::vector<FEditorTabSpawner>& all() const { return _spawners; }

  private:
    std::vector<FEditorTabSpawner> _spawners;
};

YA_GAME_EDITOR_API void registerBuiltinEditorTabSpawners(EditorTabSpawnerRegistry& registry);

} // namespace ya
