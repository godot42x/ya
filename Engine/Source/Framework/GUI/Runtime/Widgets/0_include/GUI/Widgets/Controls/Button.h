#pragma once

#include "GUI/Layout/UIContentLayout.h"
#include "GUI/Widgets/Controls/Text.h"
#include "GUI/Binding/Reactive.h"
#include "GUI/Widgets/Theme.h"
#include "GUI/Widgets/UIElement.h"
#include "Core/Delegate.h"

#include <functional>
#include <memory>

namespace ya
{

/// Button: single-child content control (Slate ContentControl). It has no
/// text property; a typical label is a UIText child constructed into the
/// content slot. Hover/pressed/focused states follow the Phase 2 focus
/// contract.
///
/// Input semantics:
///   - pointer press requests tree focus and starts a pointer capture
///     session; release completes the click (also when the pointer left the
///     widget mid-press, via capture) and ends the session;
///   - Enter / Space on the focused button broadcasts the same onClicked as
///     the mouse click;
///   - detach while pressed clears all transient state (tree + widget).
/// Whoever cares about the click listens to onClicked (C++, or a script via
/// its button handle); the button names no handler and carries no action id.
/// Listeners are runtime-only (not serialized); hit testing is driven by the
/// tree walker.
struct YA_GUI_API UIButton : public UIElement, public UIStyledWidget<UIButton, FButtonStyle>
{
    using SlotArgs = FContentSlotArgs;

    YA_REFLECT_BEGIN(UIButton, UIElement)
    YA_REFLECT_FIELD(_bLabelInkFromState)
    YA_REFLECT_END()

    YA_GUI_AUTHORED_STYLE_IO(FButtonStyle)

    explicit UIButton(std::string name = "Button") : UIElement(std::move(name), "button")
    {
        _hitFilter = EWidgetHitFilter::Stop;
        // Buttons take part in Tab traversal (focus contract, Phase 2).
        _focusPolicy = EWidgetFocusPolicy::Focusable;
        bindHostLayout(_contentLayout);
    }

    [[nodiscard]] type_index_t getTypeIndex() const override { return ya::type_index_v<UIButton>; }

    [[nodiscard]] UISingleChildLayout&       getContentLayout() { return _contentLayout; }
    [[nodiscard]] const UISingleChildLayout& getContentLayout() const { return _contentLayout; }
    void                                     setContentPadding(glm::vec2 value) { _contentLayout.setPadding(value); }
    [[nodiscard]] glm::vec2                  getContentPadding() const
    {
        const FMargin& padding = _contentLayout.getPadding();
        return {padding.left, padding.top};
    }
    void appendRuntimeLayoutDiagnostics(nlohmann::json& node) const override
    {
        node["type"]    = "singleChild";
        node["padding"] = {{"x", getContentPadding().x}, {"y", getContentPadding().y}};
    }

    // Runtime-only state (not serialized). VisualFlag auto-marks the button
    // paint-dirty on change, so hover/pressed/focused re-paint immediately.
    VisualFlag            _bHovered{*this};
    VisualFlag            _bPressed{*this};
    VisualFlag            _bFocused{*this};
    /// Presenter-owned selection (active mode in a button group, current
    /// tool). Paints `selectedFill`, which loses to the disabled state — a
    /// disabled button never reads as selected.
    VisualFlag            _bSelected{*this};
    /// Pointer click or keyboard activation. Listeners may detach the button.
    MulticastDelegate<void()> onClicked;

    /// Reactive enabled binding (paint-dirty). Disabled dims the fill color.
    void               bindEnabled(std::shared_ptr<Reactive<bool>> ref) { _enabledBinding = std::move(ref); }
    [[nodiscard]] bool resolvedEnabled() const
    {
        return isEnabledInTree() && (!_enabledBinding || _enabledBinding->get());
    }

    void               setSelected(bool selected) { _bSelected = selected; }
    [[nodiscard]] bool isSelected() const { return _bSelected; }

    /// Ink for the CURRENT state, from FButtonStyle.
    [[nodiscard]] glm::vec4 resolvedTextColor() const;

    /// Name the part this button colours. The button pushes its per-state ink
    /// into that part on every state change; paint never looks up the tree.
    void bindLabel(UIElementRef label);
    [[nodiscard]] UIElement* getBoundLabel() const { return _label.lock().get(); }
    /// Whether the bound label follows this button's state ink. Default true.
    void setLabelInkFromState(bool value);
    [[nodiscard]] bool isLabelInkFromState() const { return _bLabelInkFromState; }
    /// Re-push the current state ink after a caller changed an input.
    void pushLabelInk();

    void paintSelf(UIFrameBuilder& builder) override;
    void appendRuntimeDiagnostics(nlohmann::json& node, const WidgetTree& tree) const override;
    bool handleInputEvent(const Event& event, const WidgetEventContext& ctx) override;
    bool isHoverable() const override { return true; }
    void onPointerEnter() override
    {
        _bHovered = true;
        pushLabelInk();
    }
    void onPointerLeave() override
    {
        _bHovered = false;
        pushLabelInk();
    }
    void resetHoverState() override { onPointerLeave(); }
    void onEnabledChanged(bool /*bEnabled*/) override { pushLabelInk(); }
    /// A colour resolved before the button entered the tree was resolved
    /// against no theme; re-push once attached.
    void onAttached() override { pushLabelInk(); }
    void clearTransientInputState() override;
    void onFocusGained(bool bFromKeyboard) override { _bFocused = bFromKeyboard; }
    void onFocusLost() override { _bFocused = false; }

    // Content-slot layout (Slate ContentControl model): the button binds
    // UISingleChildLayout as its host layout. Desired size is content +
    // padding; authored size lives on the parent-owned slot.
    [[nodiscard]] glm::vec2 computeDesiredSize() const override;
    /// The button owns its content box via UISingleChildLayout, so the label's
    /// intent lives on the edge: fill (default) or align at desired size.
    [[nodiscard]] std::unique_ptr<UISlot> createSlotForChild(UIElement& child) override;

  private:
    std::weak_ptr<UIElement> _label;
    bool                     _bLabelInkFromState = true;

    void activate();

    UISingleChildLayout             _contentLayout;
    std::shared_ptr<Reactive<bool>> _enabledBinding;
};

} // namespace ya
