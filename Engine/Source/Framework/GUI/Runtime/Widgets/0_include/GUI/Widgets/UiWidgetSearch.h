#pragma once

#include "GUI/Widgets/UIElement.h"

#include <cstdint>
#include <string>
#include <vector>

namespace ya
{

/// One widget an automation client can point at: where it is, what it says, and
/// whether it would take input right now. Rects are laid-out logical points in
/// the tree's own coordinate space -- the same space a pointer event arrives in,
/// so a caller can click what it found without converting anything.
struct UiWidgetMatch
{
    std::string name;
    std::string type;
    std::string text;
    std::string value;
    float       x       = 0.0f;
    float       y       = 0.0f;
    float       width   = 0.0f;
    float       height  = 0.0f;
    // The part of the rect the screen still shows after every self-clipping
    // ancestor. clipped = the widget is (partly) scrolled out of view; a caller
    // that crops must use visibleX/Y/W/H, not x/y/width/height.
    float       visibleX       = 0.0f;
    float       visibleY       = 0.0f;
    float       visibleWidth   = 0.0f;
    float       visibleHeight  = 0.0f;
    bool        clipped        = false;
    bool        visible = false;
    bool        enabled = false;
};

/// What to look for. `text` matches a case-insensitive substring of the label the
/// widget shows; `id` matches one of its name. Both empty matches nothing: "every
/// widget in the window" is a tree dump, and the callers that want one can walk
/// the tree themselves.
struct UiWidgetQuery
{
    std::string text;
    std::string id;
    uint32_t    limit = 16;
};

/// Widgets under `root` that match `query`, in tree order. `visible` is the
/// widget's own visibility plus its ancestors' clipping (a row scrolled out of a
/// viewport is not visible), so "found but not visible" is a usable answer: it
/// says the target exists and where it would be, not that it can be clicked yet.
/// `enabled` follows the widget's effective enabled state, including the menu
/// item's own flag -- a disabled menu row keeps its label and rect but refuses
/// selection, and callers assert on exactly that.
[[nodiscard]] YA_GUI_API std::vector<UiWidgetMatch> findWidgets(const UIElement& root, const UiWidgetQuery& query);

} // namespace ya
