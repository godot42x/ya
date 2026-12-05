#include "GUI/Widgets/UiWidgetSearch.h"

#include "GUI/Widgets/Controls/Button.h"
#include "GUI/Widgets/Controls/ComboBox.h"
#include "GUI/Widgets/Controls/Expander.h"
#include "GUI/Widgets/Controls/Menu.h"
#include "GUI/Widgets/Controls/RadioButton.h"
#include "GUI/Widgets/Controls/TabBar.h"
#include "GUI/Widgets/Controls/Text.h"

#include <algorithm>
#include <cctype>

namespace ya
{
namespace
{

std::string toLower(std::string_view text)
{
    std::string lowered(text);
    std::transform(lowered.begin(), lowered.end(), lowered.begin(),
                   [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    return lowered;
}

bool containsFold(std::string_view haystack, std::string_view needle)
{
    return toLower(haystack).find(toLower(needle)) != std::string::npos;
}

/// The control's kind, as a stable word. Not the C++ type name: callers filter
/// and assert on this, and a rename of the class must not silently change what
/// "combo" means to a test.
const char* typeTag(const UIElement& element)
{
    if (dynamic_cast<const UIText*>(&element)) {
        return "text";
    }
    if (dynamic_cast<const UITabButton*>(&element)) {
        return "tab";
    }
    if (dynamic_cast<const UIMenuItem*>(&element)) {
        return "menu_item";
    }
    if (dynamic_cast<const UIComboBox*>(&element)) {
        return "combo";
    }
    if (dynamic_cast<const UIRadioButton*>(&element)) {
        return "radio";
    }
    if (dynamic_cast<const UIExpander*>(&element)) {
        return "expander";
    }
    if (dynamic_cast<const UIButton*>(&element)) {
        return "button";
    }
    return "widget";
}

/// The label the widget shows. Check boxes and buttons carry theirs in a child
/// text, which the walk returns on its own, so a row is found by the text it
/// really displays rather than by a copy of it.
std::string displayText(const UIElement& element)
{
    if (const auto* text = dynamic_cast<const UIText*>(&element)) {
        return text->getText();
    }
    if (const auto* tab = dynamic_cast<const UITabButton*>(&element)) {
        return tab->_label;
    }
    if (const auto* item = dynamic_cast<const UIMenuItem*>(&element)) {
        return item->_label;
    }
    if (const auto* radio = dynamic_cast<const UIRadioButton*>(&element)) {
        return radio->_label;
    }
    if (const auto* expander = dynamic_cast<const UIExpander*>(&element)) {
        return expander->getTitle();
    }
    return {};
}

/// The state the widget reports, where it has one worth reading: a combo's
/// current choice is the thing a test asserts on ("TAA is selected"), and it is
/// also how a caller finds the combo it wants to click.
std::string displayValue(const UIElement& element)
{
    if (const auto* combo = dynamic_cast<const UIComboBox*>(&element)) {
        return combo->currentLabel();
    }
    return {};
}

bool isEnabledForInput(const UIElement& element)
{
    if (!element.isEnabledInTree()) {
        return false;
    }
    // A menu row carries its own enabled flag: the row stays in the popup and
    // keeps its label, but selecting it does nothing.
    if (const auto* item = dynamic_cast<const UIMenuItem*>(&element)) {
        return item->_bEnabled;
    }
    return true;
}

bool intersects(const Rect2D& a, const Rect2D& b)
{
    return a.pos.x < b.pos.x + b.extent.x && b.pos.x < a.pos.x + a.extent.x &&
           a.pos.y < b.pos.y + b.extent.y && b.pos.y < a.pos.y + a.extent.y;
}

/// Visible means "inside every ancestor's box", not just its own flag: a row
/// scrolled out of a viewport is still attached, still laid out, and not on
/// screen -- and automation has to scroll to it instead of clicking where it
/// would have been.
bool isVisibleOnScreen(const UIElement& element)
{
    if (!element.isVisibleInTree()) {
        return false;
    }
    Rect2D visibleRect = element.getLayoutRect();
    for (const UIElement* ancestor = element.getParent(); ancestor != nullptr;
         ancestor = ancestor->getParent()) {
        if (!intersects(visibleRect, ancestor->getLayoutRect())) {
            return false;
        }
    }
    return true;
}

void collect(const UIElement& element, const UiWidgetQuery& query, std::vector<UiWidgetMatch>& out)
{
    if (out.size() >= query.limit) {
        return;
    }
    const std::string text = displayText(element);
    const bool bTextMatch  = !query.text.empty() && !text.empty() && containsFold(text, query.text);
    const bool bIdMatch    = !query.id.empty() && containsFold(element._name, query.id);
    if (bTextMatch || bIdMatch) {
        const Rect2D& rect    = element.getLayoutRect();
        const Rect2D  visible = element.visibleRectInTree();
        const bool    clipped = visible.extent.x < rect.extent.x - 0.5f ||
                                visible.extent.y < rect.extent.y - 0.5f;
        out.push_back(UiWidgetMatch{
            .name    = element._name,
            .type    = typeTag(element),
            .text    = text,
            .value   = displayValue(element),
            .x       = rect.pos.x,
            .y       = rect.pos.y,
            .width   = rect.extent.x,
            .height  = rect.extent.y,
            .visibleX      = visible.pos.x,
            .visibleY      = visible.pos.y,
            .visibleWidth  = visible.extent.x,
            .visibleHeight = visible.extent.y,
            .clipped       = clipped,
            .visible       = isVisibleOnScreen(element),
            .enabled       = isEnabledForInput(element),
        });
        if (out.size() >= query.limit) {
            return;
        }
    }
    for (const auto& child : element.getChildren()) {
        if (child) {
            collect(*child, query, out);
        }
    }
}

} // namespace

std::vector<UiWidgetMatch> findWidgets(const UIElement& root, const UiWidgetQuery& query)
{
    std::vector<UiWidgetMatch> matches;
    if (query.text.empty() && query.id.empty()) {
        return matches;
    }
    collect(root, query, matches);
    return matches;
}

} // namespace ya
