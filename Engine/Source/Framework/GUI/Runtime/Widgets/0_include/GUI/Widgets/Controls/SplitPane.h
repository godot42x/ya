#pragma once

#include "GUI/Layout/UIContentLayout.h"
#include "GUI/Layout/UISplitLayout.h"
#include "GUI/Binding/Reactive.h"
#include "GUI/Widgets/Theme.h"
#include "GUI/Widgets/UIElement.h"

#include <memory>
#include <functional>

namespace ya
{

/// Split pane: interaction/paint host for UISplitLayout. The layout owns
/// orientation, ratio, limits, padding and child geometry; this widget owns
/// divider drag transient state, per-pane clipping and visual styling.
///
/// Contract:
///   - UISplitLayout arranges the first two children and owns all split
///     geometry;
///   - each pane is its own clip region: paint clips every child to its
///     arranged pane rect so content never bleeds across the divider or
///     outside the split;
///   - the divider drag session owns pointer capture for its whole duration;
///   - dragging only invalidates layout: the next snapshot re-lays out both
///     panes; GPU state is never touched by the drag;
///   - no dock / tab stack / floating windows in this primitive.
struct YA_GUI_API UISplitPane : public UIElement, public UIStyledWidget<UISplitPane, FSplitPaneStyle>
{
    using SlotArgs = FContentSlotArgs;

    YA_REFLECT_BEGIN(UISplitPane, UIElement)
        YA_REFLECT_FIELD(_splitLayout, .instanceEditable())
    YA_REFLECT_END()

    YA_GUI_AUTHORED_STYLE_IO(FSplitPaneStyle)

    explicit UISplitPane(std::string name = "SplitPane") : UIElement(std::move(name), "split")
    {
        _hitFilter = EWidgetHitFilter::Stop;
        _focusPolicy = EWidgetFocusPolicy::Focusable;
        bindHostLayout(_splitLayout);
    }

    [[nodiscard]] type_index_t getTypeIndex() const override { return ya::type_index_v<UISplitPane>; }

    [[nodiscard]] UISplitLayout& getSplitLayout() { return _splitLayout; }
    [[nodiscard]] const UISplitLayout& getSplitLayout() const { return _splitLayout; }
    void                               appendRuntimeLayoutDiagnostics(nlohmann::json& node) const override
    {
        const auto& l            = _splitLayout;
        node["type"]             = "split";
        node["orientation"]      = l.getOrientation() == ESplitOrientation::Vertical ? "vertical" : "horizontal";
        node["ratio"]            = l.getSplitRatio();
        node["dividerThickness"] = l.getDividerThickness();
        node["minFirstExtent"]   = l.getMinFirstExtent();
        node["minSecondExtent"]  = l.getMinSecondExtent();
    }
    void setOrientation(ESplitOrientation value) { _splitLayout.setOrientation(value); }
    void setSplitRatio(float value) { _splitLayout.setSplitRatio(value); }
    void setMinFirstExtent(float value) { _splitLayout.setMinFirstExtent(value); }
    void setMinSecondExtent(float value) { _splitLayout.setMinSecondExtent(value); }
    void setDividerThickness(float value) { _splitLayout.setDividerThickness(value); }
    void setSplitRatioChangedCallback(std::function<void(float)> callback) { _onSplitRatioChanged = std::move(callback); }
    /// The installed callback, for readers that need to wrap or prove it (the
    /// handler-lifetime evidence suite invokes it in its RED arm).
    [[nodiscard]] const std::function<void(float)>& splitRatioChangedCallback() const { return _onSplitRatioChanged; }
    void setPadding(glm::vec2 value) { _splitLayout.setPadding(value); }
    [[nodiscard]] ESplitOrientation getOrientation() const { return _splitLayout.getOrientation(); }
    [[nodiscard]] float getSplitRatio() const { return _splitLayout.getSplitRatio(); }
    [[nodiscard]] float getMinFirstExtent() const { return _splitLayout.getMinFirstExtent(); }
    [[nodiscard]] float getMinSecondExtent() const { return _splitLayout.getMinSecondExtent(); }
    [[nodiscard]] float getDividerThickness() const { return _splitLayout.getDividerThickness(); }

    // Drag session state (runtime only, not serialized)
    VisualFlag _bDraggingDivider{*this};
    VisualFlag _bHoveredDivider{*this};
    float      _dragStartRatio   = 0.0f;
    float      _dragStartPointer = 0.0f;
    uint64_t   _lastPressTimeMs  = 0;
    glm::vec2  _lastPressPos{0.0f, 0.0f};
    bool       _bHasLastPress    = false;

    /// Reactive split-ratio binding (layout-dirty). A write re-runs the tree's
    /// layout (measure + arrange) and re-paints. Dependency is registered at
    /// bind time (layout attributes are long-lived, not per-paint reads).
    void bindSplitRatio(std::shared_ptr<Reactive<float>> ref);

    void paintSelf(UIFrameBuilder& builder) override;
    void appendRuntimeDiagnostics(nlohmann::json& node, const WidgetTree& tree) const override;
    bool handleInputEvent(const Event& event, const WidgetEventContext& ctx) override;
    bool isHoverable() const override { return true; }
    /// The pane is hoverable only for its divider strip: hitTestSelf narrows
    /// the split's own hit region to the divider rect, so a full-area rect
    /// never steals hover/cursor from an overlapping child (e.g. a toolbar
    /// button over the top padding). Pane regions are hit by their children;
    /// padding falls through to whatever sits below.
    bool hitTestSelf(const glm::vec2& logicalPoint) const override;
    void onPointerLeave() override { _bHoveredDivider = false; }
    void resetHoverState() override { onPointerLeave(); }
    void onPointerEnter() override { _bHoveredDivider = true; }
    [[nodiscard]] ECursorType getCursor() const override
    {
        if (!_bHoveredDivider && !_bDraggingDivider) {
            return ECursorType::Arrow;
        }
        return _splitLayout.getOrientation() == ESplitOrientation::Vertical
                   ? ECursorType::ResizeEastWest
                   : ECursorType::ResizeNorthSouth;
    }
    void clearTransientInputState() override;
    [[nodiscard]] glm::vec2 computeDesiredSize() const override;
    /// Each pane owns its box via UISplitLayout, so a pane's child intent
    /// lives on the edge: fill (default) or align at desired size.
    [[nodiscard]] std::unique_ptr<UISlot> createSlotForChild(UIElement& child) override;

    /// Divider rect in tree-local logical pixels (depends on UISplitLayout's
    /// last arrangement).
    [[nodiscard]] Rect2D getDividerRect() const { return _splitLayout.getDividerRect(); }

  protected:
    void applyAssignedLayout(const Rect2D& rect) override;
    /// Clip every pane child to its arranged pane rect (GI-302: the base paint
    /// owns self rebuild/reuse; this only customizes the children context).
    void paintChildren(UIFrameBuilder& builder) override;

  private:
    void applySplitRatio(float ratio);

    UISplitLayout _splitLayout;
    std::shared_ptr<Reactive<float>> _splitRatioBinding;
    std::function<void(float)> _onSplitRatioChanged;
};

} // namespace ya
