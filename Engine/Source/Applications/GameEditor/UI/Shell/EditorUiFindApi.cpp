#include "GameEditor/UI/Shell/EditorUiFindApi.h"

#include "Core/Event.h"
#include "Core/KeyCode.h"
#include "Core/Os/OsEvent.h"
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
        {"clipped", match.clipped},
        {"visibleRect",
         {{"x", match.visibleX}, {"y", match.visibleY}, {"w", match.visibleWidth}, {"h", match.visibleHeight}}},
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
        "Returns {widgets: [{id, type, text, value, rect:{x,y,w,h}, clipped, visibleRect:{x,y,w,h}, "
        "visible, enabled}]}; clipped/visibleRect report what every self-clipping ancestor still "
        "shows, so a caller can tell a control that is scrolled out of view (crop it and you get "
        "black, not a failure) from one that is on screen. An empty "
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

    // The other half of the same domain: find says where the thing is, drive
    // puts an event on it. The events go straight into this window's tree, so
    // no pointer is warped, no window is raised and the desktop stays the
    // user's -- the difference between "a user is using the editor" and
    // "something is checking the editor".
    (void)registry.unregisterFunction("editor.ui.drive");
    registry.registerFunction(
        "editor.ui.drive",
        "Dispatches pointer/wheel events straight into one editor window's chrome tree, at the "
        "widget you name (or at x/y). Args: {window?, steps:[{kind:'move'|'click'|'wheel'|'drag', "
        "id?|text?, anchor?:[fx,fy], x?, y?, button?:'left'|'right', dx?, dy?, to?:{x,y}?, slices?}]}. "
        "drag presses at the step point, moves in slices (default 8) to the given to point or to "
        "point + dx,dy, then releases: that is how a splitter is dragged and a panel resized "
        "without touching the OS pointer. A step with id/text resolves "
        "the widget's laid-out rect at dispatch time and aims at anchor inside it (default the "
        "centre), which is what makes click-after-scroll work in one call. Returns "
        "{steps:[{kind, widget, x, y, route}], dispatched}: route says how far the event travelled "
        "(not_handled = nothing took it, handled = a widget consumed it), so a caller can tell a "
        "click on an empty spot from a click on the control. Unlike input.inject_mouse this never "
        "touches the OS pointer or the foreground window.",
        Json{{"window", {{"type", "integer"}}},
             {"steps", {{"type", "array"}}}},
        [resolve](const Json& args) -> Json {
            const auto          requested = args.value("window", 0u);
            const std::uint32_t window    = requested == 0u ? kDefaultWindowId : requested;
            const FEditorWindowTreeProbe probe = resolve(window);
            if (probe.state == EEditorWindowTreeState::NotOpen) {
                throw Error(std::format("editor.ui.drive: editor window {} is not open", window));
            }
            if (probe.state != EEditorWindowTreeState::Ready || probe.tree == nullptr ||
                probe.tree->getRoot() == nullptr) {
                throw Error(std::format("editor.ui.drive: editor window tree is not ready (window {})", window));
            }
            const auto stepsIt = args.find("steps");
            if (stepsIt == args.end() || !stepsIt->is_array()) {
                throw Error("editor.ui.drive: steps must be an array");
            }

            const UIElement& root       = *probe.tree->getRoot();
            Json             trace      = Json::array();
            std::uint32_t    dispatched = 0;
            for (const Json& step : *stepsIt) {
                if (!step.is_object()) {
                    throw Error("editor.ui.drive: every step must be an object");
                }
                const std::string kind = step.value("kind", "");

                std::string widgetName;
                glm::vec2   point{0.0f, 0.0f};
                const auto  stepId   = step.value("id", "");
                const auto  stepText = step.value("text", "");
                if (!stepId.empty() || !stepText.empty()) {
                    UiWidgetQuery query;
                    query.id    = stepId;
                    query.text  = stepText;
                    query.limit = 1;
                    const auto matches = findWidgets(root, query);
                    if (matches.empty()) {
                        throw Error(std::format("editor.ui.drive: no widget matched id '{}' text '{}'",
                                                stepId, stepText));
                    }
                    const UiWidgetMatch& match = matches.front();
                    glm::vec2            anchor{0.5f, 0.5f};
                    if (const auto a = step.find("anchor"); a != step.end() && a->is_array() && a->size() == 2) {
                        anchor = {(*a)[0].get<float>(), (*a)[1].get<float>()};
                    }
                    point      = {match.x + match.width * anchor.x, match.y + match.height * anchor.y};
                    widgetName = match.name;
                }
                else {
                    point = {step.at("x").get<float>(), step.at("y").get<float>()};
                }

                EMouse::T  button{EMouse::Left};
                const auto buttonName = step.value("button", "left");
                if (buttonName == "right") {
                    button = EMouse::Right;
                }
                else if (buttonName == "middle") {
                    button = EMouse::Middle;
                }
                else if (buttonName != "left") {
                    throw Error(std::format("editor.ui.drive: unknown button '{}'", buttonName));
                }
                const float dx = step.value("dx", 0.0f);
                const float dy = step.value("dy", 0.0f);

                // The gesture itself (which events, in what order, how a drag
                // interpolates) belongs to the input layer: OsEventPump already
                // defines it for the physical stream, so this only decides where
                // the events go. Route is the last event's answer -- the release
                // of a click, the move that ended a drag -- which is the same
                // widget the press landed on while it captured.
                glm::vec2 at           = point;
                int       routeMove    = 0;
                int       routePress   = 0;
                int       routeRelease = 0;
                int       routeWheel   = 0;
                const auto send        = [&](const Event& event) {
                    if (const auto* move = dynamic_cast<const MouseMoveEvent*>(&event)) {
                        at = {move->getX(), move->getY()};
                    }
                    const WidgetEventContext ctx{.logicalPoint = at};
                    const int handled = static_cast<int>(probe.tree->dispatchEvent(event, ctx));
                    if (dynamic_cast<const MouseMoveEvent*>(&event) != nullptr) {
                        routeMove = handled;
                    }
                    else if (dynamic_cast<const MouseButtonPressedEvent*>(&event) != nullptr) {
                        routePress = handled;
                    }
                    else if (dynamic_cast<const MouseButtonReleasedEvent*>(&event) != nullptr) {
                        routeRelease = handled;
                    }
                    else if (dynamic_cast<const MouseScrolledEvent*>(&event) != nullptr) {
                        routeWheel = handled;
                    }
                };

                if (kind == "move") {
                    OsEventPump::emitMouseMotion(send, point.x, point.y);
                }
                else if (kind == "click") {
                    OsEventPump::emitMouseClick(send, point.x, point.y, button);
                }
                else if (kind == "wheel") {
                    OsEventPump::emitMouseScroll(send, point.x, point.y, dx, dy);
                }
                else if (kind == "drag") {
                    glm::vec2 end = point + glm::vec2(dx, dy);
                    if (const auto to = step.find("to"); to != step.end() && to->is_object()) {
                        end = {to->value("x", end.x), to->value("y", end.y)};
                    }
                    const int slices = std::max(2, step.value("slices", 8));
                    OsEventPump::emitMouseDrag(send, point.x, point.y, end.x, end.y, button,
                                               static_cast<uint32_t>(slices));
                    point = end;
                }
                else {
                    throw Error(std::format("editor.ui.drive: unknown kind '{}' (move|click|wheel|drag)", kind));
                }
                // Report the step's own event: the press of a click (a tab that
                // switched is gone by its release), the wheel, the release that
                // ends a drag. Falling back keeps a pointless release from
                // hiding a handled press.
                int reported = routeMove;
                if (kind == "click") {
                    reported = routePress != 0 ? routePress : routeRelease;
                }
                else if (kind == "wheel") {
                    reported = routeWheel;
                }
                else if (kind == "drag") {
                    reported = routeRelease != 0 ? routeRelease : routeMove;
                }
                const EWidgetRouteResult route = static_cast<EWidgetRouteResult>(reported);

                trace.push_back(Json{
                    {"kind", kind},
                    {"widget", widgetName},
                    {"x", point.x},
                    {"y", point.y},
                    {"route",
                     route == EWidgetRouteResult::HandledExclusive
                         ? "handled_exclusive"
                         : (route == EWidgetRouteResult::HandledPass ? "handled" : "not_handled")},
                });
                ++dispatched;
            }
            return Json{{"steps", std::move(trace)}, {"dispatched", dispatched}};
        });
}

void unregisterEditorUiScriptApis(ScriptApiRegistry& registry)
{
    (void)registry.unregisterFunction("editor.ui.find");
}

} // namespace ya
