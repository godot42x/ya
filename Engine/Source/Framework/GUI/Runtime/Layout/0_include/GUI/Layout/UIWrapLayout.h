#pragma once

#include "GUI/Layout/UIBoxLayout.h"
#include "GUI/Layout/UILayout.h"

#include <memory>

namespace ya
{

/// Flowing layout: children sit left to right at their own size and wrap onto the next line
/// when the current line is full.
///
/// A grid of tiles is what this exists for. A box cannot express it -- it puts every child
/// on one line -- so a caller that wants wrapping has to pre-chunk children into rows, which
/// bakes the column count into the tree and stops following the width. The debug-image panel
/// hit exactly that and had to hard-code two columns.
///
/// The per-child slot is a UIBoxSlot, so intent the caller already had -- a preferred size,
/// a margin -- keeps working unchanged.
class YA_GUI_API UIWrapLayout final : public UILayout
{
public:
    [[nodiscard]] float            getSpacing() const { return _spacing; }
    [[nodiscard]] float            getLineSpacing() const { return _lineSpacing; }
    [[nodiscard]] const glm::vec2& getPadding() const { return _padding; }
    [[nodiscard]] EWidgetAlignH    getLineAlignment() const { return _lineAlignment; }

    void setSpacing(float value);
    void setLineSpacing(float value);
    void setPadding(glm::vec2 value);
    /// Where a line that does not fill the width sits: left, centred, or right.
    void setLineAlignment(EWidgetAlignH value);

    /// 0 packs each child at its own size (a flowing list). N gives every child an equal
    /// share of the width, so N line up as columns -- the tile-grid case. Width still
    /// drives it: the share is recomputed from the box on every arrange, so the tiles
    /// follow the panel instead of a column count baked into the tree.
    void     setColumns(uint32_t value);
    [[nodiscard]] uint32_t getColumns() const { return _columns; }

    /// 0 keeps the count fixed at _columns. A positive value is the narrowest a column may
    /// get: once the box can no longer hold _columns of it, the effective count falls toward
    /// one instead of squeezing every tile below a readable width. The share is still taken
    /// from the box on each arrange, so the tiles keep following the panel.
    void                 setMinColumnWidth(float value);
    [[nodiscard]] float  getMinColumnWidth() const { return _minColumnWidth; }

    [[nodiscard]] std::unique_ptr<UISlot> createSlot(UIElement& parent, UIElement& child) const override;
    [[nodiscard]] glm::vec2               measure(const UIElement& parent) const override;
    /// Wrapped height at a given width -- the answer a scroll host needs to size its
    /// content, and the one a single-line measure cannot give.
    [[nodiscard]] glm::vec2               measureForWidth(const UIElement& parent, float availableWidth) const override;
    void                                  onArrange(UIElement& parent, const Rect2D& rect) const override;

    YA_REFLECT_BEGIN(UIWrapLayout)
        YA_REFLECT_FIELD(_spacing, .instanceEditable())
        YA_REFLECT_FIELD(_lineSpacing, .instanceEditable())
        YA_REFLECT_FIELD(_padding, .instanceEditable())
        YA_REFLECT_FIELD(_lineAlignment, .instanceEditable())
        YA_REFLECT_FIELD(_columns, .instanceEditable())
        YA_REFLECT_FIELD(_minColumnWidth, .instanceEditable())
    YA_REFLECT_END()

private:
    /// Columns the given content width can hold at _minColumnWidth each. _columns == 0 (flow
    /// mode) returns 0; a zero minimum keeps the fixed count unchanged.
    [[nodiscard]] uint32_t resolveColumnCount(float contentWidth) const;

    /// Width the last arrange used. A host that does not tell this layout its width still
    /// gets the true wrapped height instead of a single line: measure() falls back to this,
    /// which costs one frame of convergence and removes any dependence on every host in the
    /// chain passing the constraint along.
    mutable float _lastArrangedWidth = 0.0f;
    uint32_t      _columns        = 0;
    float         _minColumnWidth = 0.0f;
    float         _spacing        = 0.0f;
    float         _lineSpacing   = 0.0f;
    glm::vec2     _padding       = {0.0f, 0.0f};
    EWidgetAlignH _lineAlignment = EWidgetAlignH::Left;
};

} // namespace ya
