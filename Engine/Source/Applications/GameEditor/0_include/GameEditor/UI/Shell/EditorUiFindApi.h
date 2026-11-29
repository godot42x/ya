#pragma once

#include "Core/Api.h"
#include <cstdint>
#include <functional>

namespace ya
{

struct ScriptApiRegistry;
struct WidgetTree;

/// Where one editor window's chrome tree is. Three answers, not one pointer: the
/// window may not exist, it may exist with its chrome not built yet, or the tree
/// may be ready. Collapsing the middle case into a null tree is what let the old
/// ui.find answer "no widgets" for "this domain is not up yet".
enum class EEditorWindowTreeState : uint8_t
{
    NotOpen,
    NotReady,
    Ready,
};

struct FEditorWindowTreeProbe
{
    WidgetTree*             tree  = nullptr;
    EEditorWindowTreeState state = EEditorWindowTreeState::NotOpen;
};

/// Resolve one editor window's chrome tree. window == 0 asks for the default
/// (main) window; a torn-off window passes its own id. The editor owns the
/// sessions, so it owns this resolution (EditorModule::onStart wires it to the
/// window registry); the API itself knows nothing about windows.
using EditorWindowTreeResolver = std::function<FEditorWindowTreeProbe(std::uint32_t window)>;

/// The editor UI script domain: editor.ui.* searches the editor's OWN chrome
/// tree, one window per call.
///
/// It is a different domain from game.ui.* (GameRuntime/Script/ScriptApiGameUi.h):
/// that one authors the GameUIHost's presented entries and lives exactly as long
/// as a host does; this one describes what the editor window currently shows and
/// lives exactly as long as the editor module runs. The module registers it on
/// start and removes it on stop, so a call with the editor closed answers
/// "unknown script api: editor.ui.find" instead of an empty result.
///
/// A window that exists but whose chrome tree is not built yet is an error, not
/// an empty list: the caller asked a question this domain cannot answer yet.
YA_GAME_EDITOR_API void registerEditorUiScriptApis(ScriptApiRegistry& registry, EditorWindowTreeResolver resolve);
YA_GAME_EDITOR_API void unregisterEditorUiScriptApis(ScriptApiRegistry& registry);

} // namespace ya
