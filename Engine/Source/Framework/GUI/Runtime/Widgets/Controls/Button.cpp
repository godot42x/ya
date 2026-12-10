#include "GUI/Widgets/Controls/Button.h"

#include "Core/KeyCode.h"
#include "Core/Log.h"

#include "GUI/Widgets/UIFrameSnapshot.h"
#include "GUI/Widgets/WidgetTree.h"

#include <algorithm>

namespace ya
{

glm::vec2 UIButton::computeDesiredSize() const
{
    return _contentLayout.measure(*this);
}

std::unique_ptr<UISlot> UIButton::createSlotForChild(UIElement& child)
{
    return _contentLayout.createSlot(*this, child);
}

void UIButton::paintSelf(UIFrameBuilder& builder)
{
    // Resolve the (possibly reactive) enabled flag first so the dependency is
    // recorded even when the button has no visible content to draw.
    const bool bEnabled = resolvedEnabled();

    // Theme resolution (style-system Phase 3): resolve FButtonStyle by key;
    // a themed button draws per-state FBrush (incl. disabledFill). The theme
    // generation edge + the style Reactive edge are both registered by
    // resolveThemeStyle, so a theme switch OR a style edit repaints this
    // button. When the key/theme is absent, the default-constructed style IS
    // the framework fallback (Phase 3 cleanup: no bare color fields).
    const FButtonStyle& style = resolvedStyle();
    const FBrush& fill = resolveVisualFill(visualChrome(style),
                                           composeVisualFlags(_bHovered,
                                                              _bPressed,
                                                              _bFocused,
                                                              !bEnabled,
                                                              _bSelected,
                                                              false,
                                                              false));
    builder.addBrush(_layoutRect, fill);
}

void UIButton::bindLabel(UIElementRef label)
{
    _label = label;
    // A label bound after construction must not show the family colour until
    // the pointer happens to move over the button.
    pushLabelInk();
}

void UIButton::setLabelInkFromState(bool value)
{
    if (_bLabelInkFromState == value) {
        return;
    }
    _bLabelInkFromState = value;
    if (value) {
        // Turning the policy ON must take effect NOW, not at the next state change.
        pushLabelInk();
    } else if (const UIElementRef label = _label.lock()) {
        label->onInheritedTextColor(std::nullopt);
    }
}

void UIButton::pushLabelInk()
{
    // One write per state change, not one lookup per frame. The label keeps the
    // colour in its inherited slot; the button does not know its part is text.
    if (!_bLabelInkFromState) {
        return;
    }
    if (const UIElementRef label = _label.lock()) {
        label->onInheritedTextColor(resolvedTextColor());
    }
}

glm::vec4 UIButton::resolvedTextColor() const
{
    // State priority mirrors the fill: disabled wins over everything, then
    // pressed, then hover.
    const FButtonStyle& style = resolvedStyle();
    if (!resolvedEnabled()) {
        return style.disabledTextColor;
    }
    if (_bPressed) {
        return style.pressedTextColor;
    }
    if (_bHovered) {
        return style.hoverTextColor;
    }
    return style.textColor;
}

void UIButton::appendRuntimeDiagnostics(nlohmann::json& node, const WidgetTree& tree) const
{
    (void)tree;
    node["control"] = {
        {"type", "button"},
        {"hovered", _bHovered.get()},
        {"pressed", _bPressed.get()},
        {"focused", _bFocused.get()},
        {"selected", _bSelected.get()},
    };
}

bool UIButton::handleInputEvent(const Event& event, const WidgetEventContext& ctx)
{
    const EEvent::T eventType = event.getEventType();

    // Keyboard events route to the focused widget regardless of the pointer
    // position (the host dispatches them with a point outside any rect).
    if (eventType == EEvent::KeyPressed) {
        const auto& keyEvent = static_cast<const KeyPressedEvent&>(event);
        if (!keyEvent.bRepeat && (keyEvent._keyCode == EKey::Enter || keyEvent._keyCode == EKey::Space)) {
            YA_CORE_INFO("UIButton '{}' activated by keyboard", _name);
            activate();
            return true;
        }
        // Other keys are not the button's business: they bubble as
        // NotHandled so the app layer can route them (e.g. list navigation).
        return false;
    }

    const bool bPointInside = hitTestLayoutRect(ctx.logicalPoint);
    // Pointer-captured events must reach the widget even outside its rect;
    // everything else requires the point to be inside.
    if (!ctx.bViaCapture && !bPointInside) {
        return false;
    }

    switch (eventType) {
    case EEvent::MouseButtonPressed:
        // Hover is owned exclusively by the enter/leave lifecycle
        // (WidgetTree::updateHovered). The press only requests focus and
        // capture; it must not write _bHovered here, or it can desync from
        // the tree's hover owner and leave a stale highlight.
        _bPressed = true;
        pushLabelInk();
        if (WidgetTree* tree = getTree()) {
            tree->setFocus(this);
            tree->setPointerCapture(this);
        }
        return true;
    case EEvent::MouseButtonReleased:
        if (WidgetTree* tree = getTree()) {
            tree->releasePointerCapture(this);
        }
        if (!_bPressed) {
            return false; // stray release: no press session to complete
        }
        _bPressed = false;
        pushLabelInk();
        // With pointer capture the release completes the click even when
        // the pointer left the widget (standard drag-release semantics).
        if (bPointInside || ctx.bViaCapture) {
            YA_CORE_INFO("UIButton '{}' clicked", _name);
            activate();
        }
        return true;
    case EEvent::MouseMoved:
        // Hover is resolved by WidgetTree::updateHovered (enter/leave
        // lifecycle) after routing; consume the move without touching state.
        return true;
    default:
        return false;
    }
}

void UIButton::activate()
{
    // A listener may detach or release this button; it outlives the broadcast.
    const UIElementRef self = shared_from_this();
    onClicked.broadcast();
}

void UIButton::clearTransientInputState()
{
    _bHovered = false;
    _bPressed = false;
    pushLabelInk();
}

} // namespace ya
