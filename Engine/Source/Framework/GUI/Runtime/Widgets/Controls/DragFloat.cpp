#include "GUI/Widgets/Controls/DragFloat.h"

#include "Core/KeyCode.h"
#include "Render/Resources/FontManager.h"
#include "GUI/Widgets/UIFrameSnapshot.h"
#include "GUI/Widgets/WidgetTree.h"

#include <algorithm>
#include <format>

namespace ya
{

void UIDragFloat::setValue(float value, bool bNotify)
{
    value = std::clamp(value, std::min(_min, _max), std::max(_min, _max));
    if (_value == value && !_bMixed) {
        return;
    }
    _value  = value;
    _bMixed = false;
    invalidateProperty(EUIPropertyImpact::Paint);
    if (bNotify && _onValueChanged) {
        // Same snapshot rule as UISlider::setValue: a presenter reacts to the
        // value it is being told about, not to whatever the field holds after the
        // handler wrote it back. Nothing is read from the widget afterwards.
        const auto  onValueChanged = _onValueChanged;
        const float notifiedValue  = _value;
        onValueChanged(notifiedValue);
    }
}

void UIDragFloat::setMixed(bool mixed)
{
    if (_bMixed == mixed) {
        return;
    }
    _bMixed = mixed;
    invalidateProperty(EUIPropertyImpact::Paint);
}

void UIDragFloat::setError(bool error)
{
    if (_bError == error) {
        return;
    }
    _bError = error;
    invalidateProperty(EUIPropertyImpact::Paint);
}

void UIDragFloat::adjustValue(float delta)
{
    setValue(_value + delta * _speed);
}

void UIDragFloat::beginEdit()
{
    // The handler below may commit and rebuild the row that owns this field.
    // Hold the node for the rest of the function instead of relying on the
    // entry point's retained path.
    const UIElementRef self = weak_from_this().lock();
    if (_bDragging) {
        _bDragging = false;
        if (WidgetTree* tree = getTree()) {
            tree->releasePointerCapture(this);
        }
        if (_onDragEnded) {
            const auto onDragEnded = _onDragEnded;
            onDragEnded();
        }
    }
    _bEditing   = true;
    _editBuffer = std::format("{:.{}f}", _value, _decimals);
    _edit.selectAll(_editBuffer.size());
    if (WidgetTree* tree = getTree()) {
        tree->setFocus(this);
    }
}

void UIDragFloat::commitEdit()
{
    if (!_bEditing) {
        return;
    }
    _bEditing = false;
    _edit     = {};
    // Drop the edit buffer BEFORE notifying: the handler may commit the row and
    // rebuild the inspector, so this function must not touch `this` afterwards.
    const std::string buffer = _editBuffer;
    _editBuffer.clear();
    try {
        const float parsed = std::stof(buffer);
        setValue(parsed);
    }
    catch (...) {
    }
}

void UIDragFloat::cancelEdit()
{
    _bEditing = false;
    _edit     = {};
    _editBuffer.clear();
}

void UIDragFloat::setPrefix(std::string prefix)
{
    if (_prefix == prefix) {
        return;
    }
    _prefix = std::move(prefix);
    invalidateProperty(EUIPropertyImpact::Paint);
}

void UIDragFloat::onFocusLost()
{
    // Focus can be moved by the host (tree.setFocus), not only by a route, and
    // committing runs the model's commit handler, which may rebuild the row that
    // owns this field.
    const UIElementRef self = weak_from_this().lock();
    commitEdit();
}

void UIDragFloat::paintSelf(UIFrameBuilder& builder)
{
    const FDragFloatStyle& style = resolvedStyle();
    const FBrush& fill = _bError ? style.errorFill
                       : _bDragging ? style.draggingFill
                       : _bHovered ? style.hoveredFill
                                    : style.backgroundFill;
    // The state brush owns fill + edge (FBrush::borderColor), so a hover or a
    // drag lifts the outline with the fill instead of a parallel outline field.
    builder.addBrush(_layoutRect, fill);
    auto font = builder.getFont(DEFAULT_RUNTIME_FONT_NAME, style.fontSize);
    if (!font) {
        return;
    }
    Rect2D inner = _layoutRect;
    inner.pos += style.padding;
    inner.extent = glm::max(inner.extent - style.padding * 2.0f, glm::vec2(0.0f));
    const bool bHasPrefix = !_prefix.empty();
    Rect2D valueRect = inner;
    if (bHasPrefix) {
        const float prefixW = font->measureText(_prefix) + 4.0f;
        builder.addText(inner, _prefix, style.textColor, font, EWidgetAlignH::Left, EWidgetAlignV::Center);
        valueRect.pos.x += prefixW;
        valueRect.extent.x = std::max(0.0f, inner.extent.x - prefixW);
    }
    const std::string shown = _bEditing ? _editBuffer
                                        : (_bMixed ? std::string("—")
                                                   : std::format("{:.{}f}", _value, _decimals));
    const EWidgetAlignH valueAlign = bHasPrefix ? EWidgetAlignH::Left : EWidgetAlignH::Center;
    if (_bEditing) {
        textEditPaint(builder,
                      valueRect,
                      shown,
                      _edit,
                      font,
                      style.textColor,
                      style.textColor,
                      kTextEditSelectionColor,
                      valueAlign,
                      0.0f,
                      true);
        return;
    }
    builder.addText(valueRect, shown, style.textColor, font, valueAlign, EWidgetAlignV::Center);
}

bool UIDragFloat::handleInputEvent(const Event& event, const WidgetEventContext& ctx)
{
    const EEvent::T eventType = event.getEventType();

    if (_bEditing) {
        constexpr uint32_t kEditMaxLength = 32;
        if (eventType == EEvent::KeyTyped) {
            textEditInsert(_editBuffer, _edit, static_cast<const KeyTypedEvent&>(event).getText(), kEditMaxLength);
            invalidateProperty(EUIPropertyImpact::Paint);
            return true;
        }
        if (eventType == EEvent::KeyPressed) {
            const auto& keyEvent = static_cast<const KeyPressedEvent&>(event);
            if (keyEvent._keyCode == EKey::Enter) {
                commitEdit();
                return true;
            }
            if (keyEvent._keyCode == EKey::Escape) {
                cancelEdit();
                return true;
            }
            if (textEditHandleKey(_editBuffer, _edit, keyEvent, getTree(), kEditMaxLength)) {
                invalidateProperty(EUIPropertyImpact::Paint);
                return true;
            }
            return false;
        }
        if (eventType == EEvent::MouseButtonPressed) {
            const auto& mouse = static_cast<const MouseButtonPressedEvent&>(event);
            if (mouse.GetMouseButton() != EMouse::Left) {
                return false;
            }
            auto font = FontManager::get()->getFont(DEFAULT_RUNTIME_FONT_NAME, resolvedStyle().fontSize);
            Rect2D hitRect = _layoutRect;
            EWidgetAlignH hitAlign = EWidgetAlignH::Center;
            if (!_prefix.empty() && font) {
                const glm::vec2 pad = resolvedStyle().padding;
                hitRect.pos += pad;
                hitRect.extent = glm::max(hitRect.extent - pad * 2.0f, glm::vec2(0.0f));
                const float prefixW = font->measureText(_prefix) + 4.0f;
                hitRect.pos.x += prefixW;
                hitRect.extent.x = std::max(0.0f, hitRect.extent.x - prefixW);
                hitAlign = EWidgetAlignH::Left;
            }
            _edit.setCaret(textEditHitIndex(_editBuffer, font, hitRect, ctx.logicalPoint.x,
                                            hitAlign, 0.0f),
                           false);
            if (WidgetTree* tree = getTree()) {
                tree->setPointerCapture(this);
            }
            invalidateProperty(EUIPropertyImpact::Paint);
            return true;
        }
        if (eventType == EEvent::MouseMoved && ctx.bViaCapture) {
            auto font = FontManager::get()->getFont(DEFAULT_RUNTIME_FONT_NAME, resolvedStyle().fontSize);
            Rect2D hitRect = _layoutRect;
            EWidgetAlignH hitAlign = EWidgetAlignH::Center;
            if (!_prefix.empty() && font) {
                const glm::vec2 pad = resolvedStyle().padding;
                hitRect.pos += pad;
                hitRect.extent = glm::max(hitRect.extent - pad * 2.0f, glm::vec2(0.0f));
                const float prefixW = font->measureText(_prefix) + 4.0f;
                hitRect.pos.x += prefixW;
                hitRect.extent.x = std::max(0.0f, hitRect.extent.x - prefixW);
                hitAlign = EWidgetAlignH::Left;
            }
            _edit.setCaret(textEditHitIndex(_editBuffer, font, hitRect, ctx.logicalPoint.x,
                                            hitAlign, 0.0f),
                           true);
            invalidateProperty(EUIPropertyImpact::Paint);
            return true;
        }
        if (eventType == EEvent::MouseButtonReleased) {
            if (WidgetTree* tree = getTree()) {
                tree->releasePointerCapture(this);
            }
            return true;
        }
        return false;
    }

    if (eventType == EEvent::KeyPressed) {
        const auto& keyEvent = static_cast<const KeyPressedEvent&>(event);
        if (keyEvent._keyCode == EKey::Left) {
            adjustValue(-10.0f * (keyEvent._mod & 0x1 ? 10.0f : 1.0f));
            return true;
        }
        if (keyEvent._keyCode == EKey::Right) {
            adjustValue(10.0f * (keyEvent._mod & 0x1 ? 10.0f : 1.0f));
            return true;
        }
        return false;
    }

    const bool bPointInside = hitTestLayoutRect(ctx.logicalPoint);
    if (!ctx.bViaCapture && !bPointInside) {
        return false;
    }

    switch (eventType) {
    case EEvent::MouseButtonPressed: {
        const uint64_t now     = event.getTimestampMs();
        const bool     bDouble = _bHasLastPress && (now - _lastPressTimeMs) < 400;
        _lastPressTimeMs = now;
        _bHasLastPress   = true;
        if (bDouble) {
            _bHasLastPress = false;
            beginEdit();
            return true;
        }
        _bDragging = true;
        _dragStart = ctx.logicalPoint;
        if (WidgetTree* tree = getTree()) {
            tree->setFocus(this);
            tree->setPointerCapture(this);
        }
        if (_onDragBegan) {
            // beginGesture() / undo beginMerge() can rewire or clear this
            // callback (the row may be rebuilt on gesture start). Copy first so
            // the executing closure stays alive; nothing is read afterwards.
            const auto onDragBegan = _onDragBegan;
            onDragBegan();
        }
        return true;
    }
    case EEvent::MouseMoved:
        if (_bDragging) {
            adjustValue((ctx.logicalPoint.x - _dragStart.x) * 0.1f);
            _dragStart = ctx.logicalPoint;
        }
        return true;
    case EEvent::MouseButtonReleased:
        if (_bDragging) {
            _bDragging = false;
            if (WidgetTree* tree = getTree()) {
                tree->releasePointerCapture(this);
            }
            if (_onDragEnded) {
                // Same snapshot rule as beginEdit(): the undo merge closes here
                // too. Nothing is read from the field after the call.
                const auto onDragEnded = _onDragEnded;
                onDragEnded();
            }
        }
        return true;
    default:
        return false;
    }
}

} // namespace ya
