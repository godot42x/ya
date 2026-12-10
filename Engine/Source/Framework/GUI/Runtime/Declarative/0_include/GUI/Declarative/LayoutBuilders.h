#pragma once

#include "GUI/Declarative/BuilderBase.h"

#include "GUI/Widgets/Controls/Container.h"
#include "GUI/Widgets/Controls/Border.h"
#include "GUI/Widgets/Controls/Expander.h"
#include "GUI/Widgets/Controls/Overlay.h"
#include "GUI/Widgets/Controls/Panel.h"
#include "GUI/Widgets/Controls/ScrollViewport.h"
#include "GUI/Widgets/Controls/SizeBox.h"
#include "GUI/Widgets/Controls/SplitPane.h"
#include "GUI/Widgets/Controls/WrapPanel.h"

namespace ya::ui
{

class UICanvasPanelWidgetBuilder final : public TUIWidgetChildrenBuilder<UICanvasPanel, UICanvasPanelWidgetBuilder>
{
  public:
    /// A canvas panel carries canvas layout through its parent-owned Canvas slot.
    using SlotArgs = FCanvasSlotArgs;

    explicit UICanvasPanelWidgetBuilder(std::string key, std::string displayName = {})
        : TUIWidgetChildrenBuilder(kTypeIdCanvasPanel, std::move(key), std::move(displayName))
    {
    }

    using TUIWidgetChildrenBuilder::child;

    UICanvasPanelWidgetBuilder& child(UIElementRef node, const FCanvasSlotArgs& slot) &
    {
        this->applySlotArgs(std::move(node), slot);
        return *this;
    }

    UICanvasPanelWidgetBuilder&& child(UIElementRef node, const FCanvasSlotArgs& slot) &&
    {
        this->applySlotArgs(std::move(node), slot);
        return std::move(*this);
    }

    template<UIWidgetBuilder TChild>
    UICanvasPanelWidgetBuilder& child(TChild&& builder, const FCanvasSlotArgs& slot) &
    {
        this->applySlotArgs(takeMountRef(std::forward<TChild>(builder)), slot);
        return *this;
    }

    template<UIWidgetBuilder TChild>
    UICanvasPanelWidgetBuilder&& child(TChild&& builder, const FCanvasSlotArgs& slot) &&
    {
        this->applySlotArgs(takeMountRef(std::forward<TChild>(builder)), slot);
        return std::move(*this);
    }
};

class UIBorderWidgetBuilder final : public TUIWidgetChildrenBuilder<UIBorder, UIBorderWidgetBuilder>
{
  public:
    using SlotArgs = FContentSlotArgs;

    explicit UIBorderWidgetBuilder(std::string key, std::string displayName = {})
        : TUIWidgetChildrenBuilder(kTypeIdBorder, std::move(key), std::move(displayName))
    {
    }

    [[nodiscard]] UIBorderWidgetBuilder& setColor(const glm::vec4& value) &
    {
        _widget->setColor(value);
        return *this;
    }

    [[nodiscard]] UIBorderWidgetBuilder&& setColor(const glm::vec4& value) &&
    {
        _widget->setColor(value);
        return std::move(*this);
    }

    [[nodiscard]] UIBorderWidgetBuilder& setCornerRadius(float value) &
    {
        _widget->setCornerRadius(value);
        return *this;
    }

    [[nodiscard]] UIBorderWidgetBuilder&& setCornerRadius(float value) &&
    {
        _widget->setCornerRadius(value);
        return std::move(*this);
    }

    [[nodiscard]] UIBorderWidgetBuilder& setPadding(FMargin value) &
    {
        _widget->setPadding(value);
        return *this;
    }

    [[nodiscard]] UIBorderWidgetBuilder&& setPadding(FMargin value) &&
    {
        _widget->setPadding(value);
        return std::move(*this);
    }

    using TUIWidgetChildrenBuilder::child;

    UIBorderWidgetBuilder& child(UIElementRef node, const FContentSlotArgs& slot) &
    {
        this->applySlotArgs(std::move(node), slot);
        return *this;
    }

    UIBorderWidgetBuilder&& child(UIElementRef node, const FContentSlotArgs& slot) &&
    {
        this->applySlotArgs(std::move(node), slot);
        return std::move(*this);
    }

    template<UIWidgetBuilder TChild>
    UIBorderWidgetBuilder& child(TChild&& builder, const FContentSlotArgs& slot) &
    {
        this->applySlotArgs(takeMountRef(std::forward<TChild>(builder)), slot);
        return *this;
    }

    template<UIWidgetBuilder TChild>
    UIBorderWidgetBuilder&& child(TChild&& builder, const FContentSlotArgs& slot) &&
    {
        this->applySlotArgs(takeMountRef(std::forward<TChild>(builder)), slot);
        return std::move(*this);
    }
};

class UIContainerWidgetBuilder final : public TUIWidgetChildrenBuilder<UIContainer, UIContainerWidgetBuilder>
{
  public:
    /// Box hosts share space along the main axis through Box slots.
    using SlotArgs = FBoxSlotArgs;

    explicit UIContainerWidgetBuilder(std::string key, std::string displayName = {},
                                      EWidgetBoxLayout direction = EWidgetBoxLayout::Vertical)
        : TUIWidgetChildrenBuilder(kTypeIdContainer, std::move(key), std::move(displayName))
    {
        _widget->setDirection(direction);
    }

    [[nodiscard]] UIContainerWidgetBuilder& setDirection(EWidgetBoxLayout value) &
    {
        _widget->setDirection(value);
        return *this;
    }

    [[nodiscard]] UIContainerWidgetBuilder&& setDirection(EWidgetBoxLayout value) &&
    {
        _widget->setDirection(value);
        return std::move(*this);
    }

    [[nodiscard]] UIContainerWidgetBuilder& setSpacing(float value) &
    {
        _widget->setSpacing(value);
        return *this;
    }

    [[nodiscard]] UIContainerWidgetBuilder&& setSpacing(float value) &&
    {
        _widget->setSpacing(value);
        return std::move(*this);
    }

    [[nodiscard]] UIContainerWidgetBuilder& setPadding(const glm::vec2& value) &
    {
        _widget->setPadding(value);
        return *this;
    }

    [[nodiscard]] UIContainerWidgetBuilder&& setPadding(const glm::vec2& value) &&
    {
        _widget->setPadding(value);
        return std::move(*this);
    }

    [[nodiscard]] UIContainerWidgetBuilder& setClipChildren(bool value) &
    {
        _widget->setClipChildren(value);
        return *this;
    }

    [[nodiscard]] UIContainerWidgetBuilder&& setClipChildren(bool value) &&
    {
        _widget->setClipChildren(value);
        return std::move(*this);
    }

    [[nodiscard]] UIContainerWidgetBuilder& setMainAxisAlignment(EWidgetMainAxisAlignment value) &
    {
        _widget->setMainAxisAlignment(value);
        return *this;
    }

    [[nodiscard]] UIContainerWidgetBuilder&& setMainAxisAlignment(EWidgetMainAxisAlignment value) &&
    {
        _widget->setMainAxisAlignment(value);
        return std::move(*this);
    }

    [[nodiscard]] UIContainerWidgetBuilder& setStretchLastChild(bool value) &
    {
        _widget->setStretchLastChild(value);
        return *this;
    }

    [[nodiscard]] UIContainerWidgetBuilder&& setStretchLastChild(bool value) &&
    {
        _widget->setStretchLastChild(value);
        return std::move(*this);
    }

    using TUIWidgetChildrenBuilder::child;

    UIContainerWidgetBuilder& child(UIElementRef node, const FBoxSlotArgs& slot) &
    {
        this->applySlotArgs(std::move(node), slot);
        return *this;
    }

    UIContainerWidgetBuilder&& child(UIElementRef node, const FBoxSlotArgs& slot) &&
    {
        this->applySlotArgs(std::move(node), slot);
        return std::move(*this);
    }

    template<UIWidgetBuilder TChild>
    UIContainerWidgetBuilder& child(TChild&& builder, const FBoxSlotArgs& slot) &
    {
        this->applySlotArgs(takeMountRef(std::forward<TChild>(builder)), slot);
        return *this;
    }

    template<UIWidgetBuilder TChild>
    UIContainerWidgetBuilder&& child(TChild&& builder, const FBoxSlotArgs& slot) &&
    {
        this->applySlotArgs(takeMountRef(std::forward<TChild>(builder)), slot);
        return std::move(*this);
    }
};

class UIWrapPanelWidgetBuilder final : public TUIWidgetChildrenBuilder<UIWrapPanel, UIWrapPanelWidgetBuilder>
{
  public:
    /// A wrap host arranges box slots: each child keeps its own preferred size
    /// unless the column count overrides it.
    using SlotArgs = FBoxSlotArgs;

    explicit UIWrapPanelWidgetBuilder(std::string key, std::string displayName = {})
        : TUIWidgetChildrenBuilder(kTypeIdWrapPanel, std::move(key), std::move(displayName))
    {
    }

    [[nodiscard]] UIWrapPanelWidgetBuilder& setSpacing(float value) &
    {
        _widget->setSpacing(value);
        return *this;
    }

    [[nodiscard]] UIWrapPanelWidgetBuilder&& setSpacing(float value) &&
    {
        _widget->setSpacing(value);
        return std::move(*this);
    }

    [[nodiscard]] UIWrapPanelWidgetBuilder& setLineSpacing(float value) &
    {
        _widget->setLineSpacing(value);
        return *this;
    }

    [[nodiscard]] UIWrapPanelWidgetBuilder&& setLineSpacing(float value) &&
    {
        _widget->setLineSpacing(value);
        return std::move(*this);
    }

    [[nodiscard]] UIWrapPanelWidgetBuilder& setPadding(glm::vec2 value) &
    {
        _widget->setPadding(value);
        return *this;
    }

    [[nodiscard]] UIWrapPanelWidgetBuilder&& setPadding(glm::vec2 value) &&
    {
        _widget->setPadding(value);
        return std::move(*this);
    }

    [[nodiscard]] UIWrapPanelWidgetBuilder& setLineAlignment(EWidgetAlignH value) &
    {
        _widget->setLineAlignment(value);
        return *this;
    }

    [[nodiscard]] UIWrapPanelWidgetBuilder&& setLineAlignment(EWidgetAlignH value) &&
    {
        _widget->setLineAlignment(value);
        return std::move(*this);
    }

    /// 0 flows each child at its own size; N gives every child an equal share of
    /// the width, so N of them read as columns that follow the host's width.
    [[nodiscard]] UIWrapPanelWidgetBuilder& setColumns(uint32_t value) &
    {
        _widget->setColumns(value);
        return *this;
    }

    [[nodiscard]] UIWrapPanelWidgetBuilder&& setColumns(uint32_t value) &&
    {
        _widget->setColumns(value);
        return std::move(*this);
    }

    /// Narrowest a column may get before the count falls toward one. 0 keeps the count
    /// fixed at setColumns; a positive value reflows instead of squeezing the tiles.
    [[nodiscard]] UIWrapPanelWidgetBuilder& setMinColumnWidth(float value) &
    {
        _widget->setMinColumnWidth(value);
        return *this;
    }

    [[nodiscard]] UIWrapPanelWidgetBuilder&& setMinColumnWidth(float value) &&
    {
        _widget->setMinColumnWidth(value);
        return std::move(*this);
    }

    using TUIWidgetChildrenBuilder::child;

    UIWrapPanelWidgetBuilder& child(UIElementRef node, const FBoxSlotArgs& slot) &
    {
        this->applySlotArgs(std::move(node), slot);
        return *this;
    }

    UIWrapPanelWidgetBuilder&& child(UIElementRef node, const FBoxSlotArgs& slot) &&
    {
        this->applySlotArgs(std::move(node), slot);
        return std::move(*this);
    }

    template<UIWidgetBuilder TChild>
    UIWrapPanelWidgetBuilder& child(TChild&& builder, const FBoxSlotArgs& slot) &
    {
        this->applySlotArgs(takeMountRef(std::forward<TChild>(builder)), slot);
        return *this;
    }

    template<UIWidgetBuilder TChild>
    UIWrapPanelWidgetBuilder&& child(TChild&& builder, const FBoxSlotArgs& slot) &&
    {
        this->applySlotArgs(takeMountRef(std::forward<TChild>(builder)), slot);
        return std::move(*this);
    }
};

class UISplitPaneWidgetBuilder final : public TUIWidgetChildrenBuilder<UISplitPane, UISplitPaneWidgetBuilder>
{
  public:
    /// Split hosts position two panes by ratio. Pane content uses a content slot.
    using SlotArgs = FContentSlotArgs;

    explicit UISplitPaneWidgetBuilder(std::string key, std::string displayName = {})
        : TUIWidgetChildrenBuilder(kTypeIdSplitPane, std::move(key), std::move(displayName))
    {
    }

    // The split owns the main axis via the ratio, so a pane's only intent is
    // its cross-axis placement. The using keeps plain child(node) visible.
    using TUIWidgetChildrenBuilder::child;

    UISplitPaneWidgetBuilder& child(UIElementRef node, const FContentSlotArgs& slot) &
    {
        this->applySlotArgs(std::move(node), slot);
        return *this;
    }
    UISplitPaneWidgetBuilder&& child(UIElementRef node, const FContentSlotArgs& slot) &&
    {
        this->applySlotArgs(std::move(node), slot);
        return std::move(*this);
    }

    template<UIWidgetBuilder TChild>
    UISplitPaneWidgetBuilder& child(TChild&& builder, const FContentSlotArgs& slot) &
    {
        this->applySlotArgs(takeMountRef(std::forward<TChild>(builder)), slot);
        return *this;
    }
    template<UIWidgetBuilder TChild>
    UISplitPaneWidgetBuilder&& child(TChild&& builder, const FContentSlotArgs& slot) &&
    {
        this->applySlotArgs(takeMountRef(std::forward<TChild>(builder)), slot);
        return std::move(*this);
    }

    [[nodiscard]] UISplitPaneWidgetBuilder& setOrientation(ESplitOrientation value) &
    {
        _widget->setOrientation(value);
        return *this;
    }

    [[nodiscard]] UISplitPaneWidgetBuilder&& setOrientation(ESplitOrientation value) &&
    {
        _widget->setOrientation(value);
        return std::move(*this);
    }

    [[nodiscard]] UISplitPaneWidgetBuilder& setSplitRatio(float value) &
    {
        _widget->setSplitRatio(value);
        return *this;
    }

    [[nodiscard]] UISplitPaneWidgetBuilder&& setSplitRatio(float value) &&
    {
        _widget->setSplitRatio(value);
        return std::move(*this);
    }

    [[nodiscard]] UISplitPaneWidgetBuilder& setMinFirstExtent(float value) &
    {
        _widget->setMinFirstExtent(value);
        return *this;
    }

    [[nodiscard]] UISplitPaneWidgetBuilder&& setMinFirstExtent(float value) &&
    {
        _widget->setMinFirstExtent(value);
        return std::move(*this);
    }

    [[nodiscard]] UISplitPaneWidgetBuilder& setMinSecondExtent(float value) &
    {
        _widget->setMinSecondExtent(value);
        return *this;
    }

    [[nodiscard]] UISplitPaneWidgetBuilder&& setMinSecondExtent(float value) &&
    {
        _widget->setMinSecondExtent(value);
        return std::move(*this);
    }

    [[nodiscard]] UISplitPaneWidgetBuilder& setPadding(glm::vec2 value) &
    {
        _widget->setPadding(value);
        return *this;
    }

    [[nodiscard]] UISplitPaneWidgetBuilder&& setPadding(glm::vec2 value) &&
    {
        _widget->setPadding(value);
        return std::move(*this);
    }

    [[nodiscard]] UISplitPaneWidgetBuilder& bindSplitRatio(std::shared_ptr<Reactive<float>> ref) &
    {
        _widget->bindSplitRatio(std::move(ref));
        return *this;
    }

    [[nodiscard]] UISplitPaneWidgetBuilder&& bindSplitRatio(std::shared_ptr<Reactive<float>> ref) &&
    {
        _widget->bindSplitRatio(std::move(ref));
        return std::move(*this);
    }
};

class UIScrollViewportWidgetBuilder final : public TUIWidgetChildrenBuilder<UIScrollViewport, UIScrollViewportWidgetBuilder>
{
  public:
    /// Single-child host: the content fills the viewport.
    using SlotArgs = FContentSlotArgs;

    explicit UIScrollViewportWidgetBuilder(std::string key, std::string displayName = {})
        : TUIWidgetChildrenBuilder(kTypeIdScrollViewport, std::move(key), std::move(displayName))
    {
    }

    [[nodiscard]] UIScrollViewportWidgetBuilder& setAxis(EScrollAxis value) &
    {
        _widget->setAxis(value);
        return *this;
    }

    [[nodiscard]] UIScrollViewportWidgetBuilder&& setAxis(EScrollAxis value) &&
    {
        _widget->setAxis(value);
        return std::move(*this);
    }

    [[nodiscard]] UIScrollViewportWidgetBuilder& setScrollStep(float value) &
    {
        _widget->setScrollStep(value);
        return *this;
    }

    [[nodiscard]] UIScrollViewportWidgetBuilder&& setScrollStep(float value) &&
    {
        _widget->setScrollStep(value);
        return std::move(*this);
    }

    // A scroll viewport owns both axes; child intent is expressed by its content slot.
    // The using keeps the plain child(node) overloads visible, since declaring
    // any child() here would otherwise hide the base set.
    using TUIWidgetChildrenBuilder::child;

    UIScrollViewportWidgetBuilder& child(UIElementRef node, const FContentSlotArgs& slot) &
    {
        this->applySlotArgs(std::move(node), slot);
        return *this;
    }
    UIScrollViewportWidgetBuilder&& child(UIElementRef node, const FContentSlotArgs& slot) &&
    {
        this->applySlotArgs(std::move(node), slot);
        return std::move(*this);
    }

    template<UIWidgetBuilder TChild>
    UIScrollViewportWidgetBuilder& child(TChild&& builder, const FContentSlotArgs& slot) &
    {
        this->applySlotArgs(takeMountRef(std::forward<TChild>(builder)), slot);
        return *this;
    }
    template<UIWidgetBuilder TChild>
    UIScrollViewportWidgetBuilder&& child(TChild&& builder, const FContentSlotArgs& slot) &&
    {
        this->applySlotArgs(takeMountRef(std::forward<TChild>(builder)), slot);
        return std::move(*this);
    }
};

class UIOverlayWidgetBuilder final : public TUIWidgetChildrenBuilder<UIOverlay, UIOverlayWidgetBuilder>
{
  public:
    /// Overlay host: layered children positioned by alignment.
    using SlotArgs = FOverlaySlotArgs;

    explicit UIOverlayWidgetBuilder(std::string key, std::string displayName = {})
        : TUIWidgetChildrenBuilder(kTypeIdOverlay, std::move(key), std::move(displayName))
    {
    }

    using TUIWidgetChildrenBuilder::child;

    UIOverlayWidgetBuilder& child(UIElementRef node, const FOverlaySlotArgs& slot) &
    {
        this->applySlotArgs(std::move(node), slot);
        return *this;
    }

    UIOverlayWidgetBuilder&& child(UIElementRef node, const FOverlaySlotArgs& slot) &&
    {
        this->applySlotArgs(std::move(node), slot);
        return std::move(*this);
    }

    template<UIWidgetBuilder TChild>
    UIOverlayWidgetBuilder& child(TChild&& builder, const FOverlaySlotArgs& slot) &
    {
        this->applySlotArgs(takeMountRef(std::forward<TChild>(builder)), slot);
        return *this;
    }

    template<UIWidgetBuilder TChild>
    UIOverlayWidgetBuilder&& child(TChild&& builder, const FOverlaySlotArgs& slot) &&
    {
        this->applySlotArgs(takeMountRef(std::forward<TChild>(builder)), slot);
        return std::move(*this);
    }
};

class UISizeBoxWidgetBuilder final : public TUIWidgetChildrenBuilder<UISizeBox, UISizeBoxWidgetBuilder>
{
  public:
    /// Single-child host: the child fills the box.
    using SlotArgs = FContentSlotArgs;

    explicit UISizeBoxWidgetBuilder(std::string key, std::string displayName = {})
        : TUIWidgetChildrenBuilder(kTypeIdSizeBox, std::move(key), std::move(displayName))
    {
    }

    [[nodiscard]] UISizeBoxWidgetBuilder& setPadding(FMargin value) &
    {
        _widget->setPadding(value);
        return *this;
    }

    [[nodiscard]] UISizeBoxWidgetBuilder&& setPadding(FMargin value) &&
    {
        _widget->setPadding(value);
        return std::move(*this);
    }

    [[nodiscard]] UISizeBoxWidgetBuilder& setPadding(glm::vec2 value) &
    {
        _widget->setPadding(value);
        return *this;
    }

    [[nodiscard]] UISizeBoxWidgetBuilder&& setPadding(glm::vec2 value) &&
    {
        _widget->setPadding(value);
        return std::move(*this);
    }

    [[nodiscard]] UISizeBoxWidgetBuilder& setWidth(float value) &
    {
        _widget->setWidthOverride(value);
        return *this;
    }

    [[nodiscard]] UISizeBoxWidgetBuilder&& setWidth(float value) &&
    {
        _widget->setWidthOverride(value);
        return std::move(*this);
    }

    [[nodiscard]] UISizeBoxWidgetBuilder& setHeight(float value) &
    {
        _widget->setHeightOverride(value);
        return *this;
    }

    [[nodiscard]] UISizeBoxWidgetBuilder&& setHeight(float value) &&
    {
        _widget->setHeightOverride(value);
        return std::move(*this);
    }

    [[nodiscard]] UISizeBoxWidgetBuilder& setMinSize(glm::vec2 value) &
    {
        _widget->setMinSize(value);
        return *this;
    }

    [[nodiscard]] UISizeBoxWidgetBuilder&& setMinSize(glm::vec2 value) &&
    {
        _widget->setMinSize(value);
        return std::move(*this);
    }

    [[nodiscard]] UISizeBoxWidgetBuilder& setMaxSize(glm::vec2 value) &
    {
        _widget->setMaxSize(value);
        return *this;
    }

    [[nodiscard]] UISizeBoxWidgetBuilder&& setMaxSize(glm::vec2 value) &&
    {
        _widget->setMaxSize(value);
        return std::move(*this);
    }

    // A size box owns both axes; child intent is expressed by its content slot.
    // The using keeps the plain child(node) overloads visible.
    using TUIWidgetChildrenBuilder::child;

    UISizeBoxWidgetBuilder& child(UIElementRef node, const FContentSlotArgs& slot) &
    {
        this->applySlotArgs(std::move(node), slot);
        return *this;
    }
    UISizeBoxWidgetBuilder&& child(UIElementRef node, const FContentSlotArgs& slot) &&
    {
        this->applySlotArgs(std::move(node), slot);
        return std::move(*this);
    }

    template<UIWidgetBuilder TChild>
    UISizeBoxWidgetBuilder& child(TChild&& builder, const FContentSlotArgs& slot) &
    {
        this->applySlotArgs(takeMountRef(std::forward<TChild>(builder)), slot);
        return *this;
    }
    template<UIWidgetBuilder TChild>
    UISizeBoxWidgetBuilder&& child(TChild&& builder, const FContentSlotArgs& slot) &&
    {
        this->applySlotArgs(takeMountRef(std::forward<TChild>(builder)), slot);
        return std::move(*this);
    }
};

class UIExpanderWidgetBuilder final : public TUIWidgetChildrenBuilder<UIExpander, UIExpanderWidgetBuilder>
{
  public:
    using SlotArgs = FBoxSlotArgs;

    explicit UIExpanderWidgetBuilder(std::string key, std::string displayName = {})
        : TUIWidgetChildrenBuilder(kTypeIdExpander, std::move(key), std::move(displayName))
    {
    }

    [[nodiscard]] UIExpanderWidgetBuilder& setFramed(bool value) &
    {
        _widget->setFramed(value);
        return *this;
    }
    [[nodiscard]] UIExpanderWidgetBuilder&& setFramed(bool value) &&
    {
        _widget->setFramed(value);
        return std::move(*this);
    }

    [[nodiscard]] UIExpanderWidgetBuilder& setTitle(std::string value) &
    {
        _widget->setTitle(std::move(value));
        return *this;
    }
    [[nodiscard]] UIExpanderWidgetBuilder&& setTitle(std::string value) &&
    {
        _widget->setTitle(std::move(value));
        return std::move(*this);
    }

    [[nodiscard]] UIExpanderWidgetBuilder& setIcon(FBrush icon) &
    {
        _widget->setIcon(std::move(icon));
        return *this;
    }
    [[nodiscard]] UIExpanderWidgetBuilder&& setIcon(FBrush icon) &&
    {
        _widget->setIcon(std::move(icon));
        return std::move(*this);
    }
    [[nodiscard]] UIExpanderWidgetBuilder& setIcon(std::string assetPath) &
    {
        _widget->setIcon(FBrush::image(std::move(assetPath)));
        return *this;
    }
    [[nodiscard]] UIExpanderWidgetBuilder&& setIcon(std::string assetPath) &&
    {
        _widget->setIcon(FBrush::image(std::move(assetPath)));
        return std::move(*this);
    }

    [[nodiscard]] UIExpanderWidgetBuilder& setDisclosureKind(EDisclosureKind kind) &
    {
        _widget->setDisclosureKind(kind);
        return *this;
    }
    [[nodiscard]] UIExpanderWidgetBuilder&& setDisclosureKind(EDisclosureKind kind) &&
    {
        _widget->setDisclosureKind(kind);
        return std::move(*this);
    }
    [[nodiscard]] UIExpanderWidgetBuilder& setDisclosureGlyphs(std::string collapsed, std::string expanded) &
    {
        _widget->setDisclosureGlyphs(std::move(collapsed), std::move(expanded));
        return *this;
    }
    [[nodiscard]] UIExpanderWidgetBuilder&& setDisclosureGlyphs(std::string collapsed, std::string expanded) &&
    {
        _widget->setDisclosureGlyphs(std::move(collapsed), std::move(expanded));
        return std::move(*this);
    }
    [[nodiscard]] UIExpanderWidgetBuilder& setDisclosureImages(FBrush collapsed, FBrush expanded = {}) &
    {
        _widget->setDisclosureImages(std::move(collapsed), std::move(expanded));
        return *this;
    }
    [[nodiscard]] UIExpanderWidgetBuilder&& setDisclosureImages(FBrush collapsed, FBrush expanded = {}) &&
    {
        _widget->setDisclosureImages(std::move(collapsed), std::move(expanded));
        return std::move(*this);
    }

    [[nodiscard]] UIExpanderWidgetBuilder& setExpanded(bool value) &
    {
        _widget->setExpanded(value);
        return *this;
    }
    [[nodiscard]] UIExpanderWidgetBuilder&& setExpanded(bool value) &&
    {
        _widget->setExpanded(value);
        return std::move(*this);
    }

    [[nodiscard]] UIExpanderWidgetBuilder& setSpacing(float value) &
    {
        _widget->setSpacing(value);
        return *this;
    }
    [[nodiscard]] UIExpanderWidgetBuilder&& setSpacing(float value) &&
    {
        _widget->setSpacing(value);
        return std::move(*this);
    }

    [[nodiscard]] UIExpanderWidgetBuilder& setPadding(const glm::vec2& value) &
    {
        _widget->setPadding(value);
        return *this;
    }
    [[nodiscard]] UIExpanderWidgetBuilder&& setPadding(const glm::vec2& value) &&
    {
        _widget->setPadding(value);
        return std::move(*this);
    }

    using TUIWidgetChildrenBuilder::child;

    /// Attach into the header's trailing actions region (`UIExpanderHeader`)
    /// instead of the collapsible body. Overlay slot semantics: `hAlign(End)`
    /// pins a control to the header's right edge. The region is created on
    /// first use and survives collapse.
    UIExpanderWidgetBuilder& headerChild(UIElementRef node, const FOverlaySlotArgs& slot) &
    {
        _widget->getHeaderActions().addDetachedChild(std::move(node), [&slot](UIElement&, UISlot& childSlot) {
            childSlot.applyArgs(slot);
        });
        return *this;
    }
    UIExpanderWidgetBuilder&& headerChild(UIElementRef node, const FOverlaySlotArgs& slot) &&
    {
        headerChild(std::move(node), slot);
        return std::move(*this);
    }

    template<UIWidgetBuilder TChild>
    UIExpanderWidgetBuilder& headerChild(TChild&& builder, const FOverlaySlotArgs& slot) &
    {
        headerChild(takeMountRef(std::forward<TChild>(builder)), slot);
        return *this;
    }
    template<UIWidgetBuilder TChild>
    UIExpanderWidgetBuilder&& headerChild(TChild&& builder, const FOverlaySlotArgs& slot) &&
    {
        headerChild(takeMountRef(std::forward<TChild>(builder)), slot);
        return std::move(*this);
    }

    UIExpanderWidgetBuilder& child(UIElementRef node, const FBoxSlotArgs& slot) &
    {
        this->applySlotArgs(std::move(node), slot);
        return *this;
    }
    UIExpanderWidgetBuilder&& child(UIElementRef node, const FBoxSlotArgs& slot) &&
    {
        this->applySlotArgs(std::move(node), slot);
        return std::move(*this);
    }

    template<UIWidgetBuilder TChild>
    UIExpanderWidgetBuilder& child(TChild&& builder, const FBoxSlotArgs& slot) &
    {
        this->applySlotArgs(takeMountRef(std::forward<TChild>(builder)), slot);
        return *this;
    }
    template<UIWidgetBuilder TChild>
    UIExpanderWidgetBuilder&& child(TChild&& builder, const FBoxSlotArgs& slot) &&
    {
        this->applySlotArgs(takeMountRef(std::forward<TChild>(builder)), slot);
        return std::move(*this);
    }
};

} // namespace ya::ui
