#include "GameEditor/UI/Shell/EditorUiFindApi.h"

#include "Core/Scripting/ScriptApiRegistry.h"
#include "GUI/Widgets/UiWidgetSearch.h"
#include "GUI/Widgets/WidgetTree.h"

#include <algorithm>
#include <cstdint>
#include <format>
#include <string>
#include <vector>

namespace ya
{
namespace
{

using Json = ScriptApiRegistry::Json;
using Error = ScriptApiRegistry::Error;

/// The default window is the main editor window; window 0 in the call means it.
constexpr std::uint32_t kDefaultWindowId = 1;

Json toJson(const UiWidgetMatch& match)
{
    return Json{
        {"id", match.name},
        {"type", match.type},
        {"text", match.text},
        {"value", match.value},
        {"rect",
         {{"x", match.x}, {"y", match.y}, {"w", match.width}, {"h", match.height}}},
        {"visible", match.visible},
        {"enabled", match.enabled},
    };
}

} // namespace

/// editor.ui.find answers "where is the thing labelled X in THIS editor window,
/// and would it take a click?". Deliberately a query: the caller still clicks
/// where it says, with the same injected input a user produces.
void registerEditorUiScriptApis(ScriptApiRegistry& registry, EditorWindowTreeResolver resolve)
{
    // Re-attach (module reload / test setup) replaces the resolver instead of
    // logging a duplicate and keeping a callable that captures a dead owner.
    (void)registry.unregisterFunction("editor.ui.find");
    registry.registerFunction(
        "editor.ui.find",
        "Finds widgets in one editor window's chrome tree by label text or name. Args: "
        "{text?, id?, limit?, window?}; text matches a case-insensitive substring of the label a "
        "widget shows, id one of its name, limit caps the matches (default 16), window is the "
        "editor window id (default: the main window; a torn-off window passes its own id). "
        "Returns {widgets: [{id, type, text, value, rect:{x,y,w,h}, visible, enabled}]}; an empty "
        "list means nothing matched. rect is in the tree's logical points -- the same space "
        "input.inject_mouse takes. This domain exists only while the editor runs (game.ui.* is the "
        "game UI domain, a different tree and lifetime), and a window whose chrome tree is not "
        "built yet raises an error instead of returning no matches.",
        Json{{"text", {{"type", "string"}}},
             {"id", {{"type", "string"}}},
             {"limit", {{"type", "integer"}}},
             {"window", {{"type", "integer"}}}},
        [resolve = std::move(resolve)](const Json& args) -> Json {
            const auto          requested = args.value("window", 0u);
            const std::uint32_t window    = requested == 0u ? kDefaultWindowId : requested;
            const FEditorWindowTreeProbe probe = resolve(window);
            if (probe.state == EEditorWindowTreeState::NotOpen) {
                throw Error(std::format("editor.ui.find: editor window {} is not open", window));
            }
            if (probe.state != EEditorWindowTreeState::Ready || probe.tree == nullptr ||
                probe.tree->getRoot() == nullptr) {
                throw Error(std::format(
                    "editor.ui.find: editor window tree is not ready (window {}): the window exists "
                    "but its chrome tree has not been built yet; call again once the editor has "
                    "ticked its first frame",
                    window));
            }
            UiWidgetQuery query;
            if (const auto it = args.find("text"); it != args.end() && it->is_string()) {
                query.text = it->get<std::string>();
            }
            if (const auto it = args.find("id"); it != args.end() && it->is_string()) {
                query.id = it->get<std::string>();
            }
            if (const auto it = args.find("limit"); it != args.end() && it->is_number_integer()) {
                const auto limit = it->get<std::int64_t>();
                query.limit      = limit <= 0 ? 0u : static_cast<std::uint32_t>(std::min<std::int64_t>(limit, 256));
            }
            Json widgets = Json::array();
            for (const UiWidgetMatch& match : findWidgets(*probe.tree->getRoot(), query)) {
                widgets.push_back(toJson(match));
            }
            return Json{{"widgets", std::move(widgets)}};
        });
}

void unregisterEditorUiScriptApis(ScriptApiRegistry& registry)
{
    (void)registry.unregisterFunction("editor.ui.find");
}

} // namespace ya
