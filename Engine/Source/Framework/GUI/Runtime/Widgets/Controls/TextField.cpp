#include "GUI/Widgets/Controls/TextField.h"

#include "Core/KeyCode.h"

#include "Render/Resources/FontManager.h"
#include "GUI/Widgets/UIFrameSnapshot.h"
#include "GUI/Widgets/WidgetTree.h"

namespace ya
{

void UITextField::setError(bool error)
{
    if (_bError == error) {
        return;
    }
    _bError = error;
    invalidateProperty(EUIPropertyImpact::Paint);
}

Rect2D UITextField::textInnerRect() const
{
    const glm::vec2 pad = resolvedStyle().padding;
    Rect2D inner = _layoutRect;
    inner.pos += pad;
    inner.extent = glm::max(inner.extent - pad * 2.0f, glm::vec2(0.0f));
    return inner;
}

void UITextField::paintSelf(UIFrameBuilder& builder)
{
    const FTextFieldStyle& style = resolvedStyle();
    const FBrush& fill = _bError ? style.errorFill
                       : _bHovered ? style.hoveredFill
                                   : style.backgroundFill;
    // Fill and edge are one brush now (see FBrush::borderColor): the field picks
    // ONE state surface and the border of that state follows.
    builder.addBrush(_layoutRect, fill);

    auto font = builder.getFont(DEFAULT_RUNTIME_FONT_NAME, resolvedFontSize());
    if (!font) {
        return;
    }

    const Rect2D inner = textInnerRect();
    const float fieldW      = inner.extent.x;
    const float caretOffset = font->measureText(_text.substr(0, _edit.caret));
    const float margin      = 4.0f;
    if (!_bFocused) {
        _scrollX = 0.0f;
    }
    else if (caretOffset > _scrollX + fieldW - margin) {
        _scrollX = caretOffset - fieldW + margin;
    }
    else if (caretOffset < _scrollX) {
        _scrollX = caretOffset;
    }

    builder.pushClip(inner);
    if (!_bFocused && _overflow == ETextOverflow::Ellipsis) {
        // Presentation only. A focused field keeps the caret path untouched (the caret has to
        // sit on real glyphs), and the buffer is never rewritten: getText(), commit payload and
        // edit offsets still describe the full value.
        const std::string painted = ellipsizeText(_text, font, fieldW);
        if (painted != _text) {
            builder.addText(inner, painted, style.textColor, font, EWidgetAlignH::Left,
                            EWidgetAlignV::Center);
            builder.popClip();
            return;
        }
    }
    textEditPaint(builder,
                  inner,
                  _text,
                  _edit,
                  font,
                  style.textColor,
                  style.caretColor,
                  style.selectionColor,
                  EWidgetAlignH::Left,
                  _scrollX,
                  _bFocused);
    builder.popClip();
}

glm::vec2 UITextField::computeIntrinsicSize() const
{
    const auto font = FontManager::get()->getFont(DEFAULT_RUNTIME_FONT_NAME, resolvedFontSize());
    if (!font) {
        return {0.0f, 0.0f};
    }
    const glm::vec2 pad = resolvedStyle().padding;
    return {font->measureText(_text) + pad.x * 2.0f, font->lineHeight + pad.y * 2.0f};
}

void UITextField::onFocusLost()
{
    _bFocused    = false;
    _bDragSelect = false;
    _edit.collapseToCaret();
    // Snapshot handler + payload: committing hands the buffer to its model, which
    // may reset `_onCommit` (destroying the closure that is running) and may write
    // the field back, which would retarget the member reference `_text`.
    //
    // The node is held too: focus can be moved by the host (tree.setFocus) rather
    // than by a route, and the commit handler may rebuild the row that owns this
    // field.
    if (const auto onCommit = _onCommit) {
        const std::string  text = _text;
        const UIElementRef self = weak_from_this().lock();
        onCommit(text);
    }
}

void UITextField::appendRuntimeDiagnostics(nlohmann::json& node, const WidgetTree& tree) const
{
    (void)tree;
    node["control"] = {
        {"type", "textField"},
        {"text", _text},
        {"cursor", getCursorIndex()},
        {"selectionStart", _edit.selectionStart()},
        {"selectionEnd", _edit.selectionEnd()},
    };
}

void UITextField::notifyTextChanged()
{
    invalidateProperty(EUIPropertyImpact::Paint);
    // The handler may reset `_onTextChanged` (destroying the closure that is
    // running) or replace the buffer from its own model. The condition copies the
    // callback and the text copy is THIS edit's payload.
    if (const auto onTextChanged = _onTextChanged) {
        const std::string text = _text;
        onTextChanged(text);
    }
}

bool UITextField::handleInputEvent(const Event& event, const WidgetEventContext& ctx)
{
    const EEvent::T eventType = event.getEventType();

    if (eventType == EEvent::KeyPressed) {
        const auto& keyEvent = static_cast<const KeyPressedEvent&>(event);
        if (keyEvent._keyCode == EKey::Enter) {
            // Same snapshot rule as onFocusLost: the handler may reset the callback
            // or commit-then-rewrite the buffer.
            if (const auto onCommit = _onCommit) {
                const std::string text = _text;
                onCommit(text);
            }
            return true;
        }
        const std::string before = _text;
        if (textEditHandleKey(_text, _edit, keyEvent, getTree(), _maxLength)) {
            if (_text != before) {
                notifyTextChanged();
            }
            else {
                invalidateProperty(EUIPropertyImpact::Paint);
            }
            return true;
        }
        return false;
    }

    if (eventType == EEvent::KeyTyped) {
        insertText(static_cast<const KeyTypedEvent&>(event).getText());
        return true;
    }

    if (eventType == EEvent::MouseButtonPressed) {
        const auto& mouse = static_cast<const MouseButtonPressedEvent&>(event);
        if (mouse.GetMouseButton() != EMouse::Left) {
            return false;
        }
        placeCaretAt(ctx.logicalPoint, false);
        _bDragSelect = true;
        if (WidgetTree* tree = getTree()) {
            tree->setFocus(this);
            tree->setPointerCapture(this);
        }
        return true;
    }

    if (eventType == EEvent::MouseMoved && (_bDragSelect || ctx.bViaCapture)) {
        placeCaretAt(ctx.logicalPoint, true);
        return true;
    }

    if (eventType == EEvent::MouseButtonReleased) {
        _bDragSelect = false;
        if (WidgetTree* tree = getTree()) {
            tree->releasePointerCapture(this);
        }
        return true;
    }

    return false;
}

void UITextField::insertText(const std::string& text)
{
    const std::string before = _text;
    textEditInsert(_text, _edit, text, _maxLength);
    if (_text != before) {
        notifyTextChanged();
    }
}

void UITextField::placeCaretAt(const glm::vec2& logicalPoint, bool bExtendSelection)
{
    auto font = FontManager::get()->getFont(DEFAULT_RUNTIME_FONT_NAME, resolvedFontSize());
    _edit.setCaret(textEditHitIndex(_text, font, textInnerRect(), logicalPoint.x, EWidgetAlignH::Left, _scrollX),
                   bExtendSelection);
    invalidateProperty(EUIPropertyImpact::Paint);
}

} // namespace ya
