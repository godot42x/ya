#include "GUI/Widgets/Controls/TextField.h"

#include "Core/KeyCode.h"

#include "Render/Resources/FontManager.h"
#include "GUI/Widgets/UIFrameSnapshot.h"
#include "GUI/Widgets/WidgetTree.h"

#include <algorithm>

namespace ya
{

namespace
{

/// U+2022 BULLET. One glyph per code point keeps the run the same length as the
/// value, so "a key is set" stays visible while its content does not - and the
/// byte width is fixed, which is what lets the index projection stay exact.
constexpr char   kSecureGlyph[]    = "\xE2\x80\xA2";
constexpr size_t kSecureGlyphBytes = 3;

size_t codePointCount(const std::string& text)
{
    size_t count = 0;
    for (size_t i = 0; i < text.size();) {
        const size_t next = textEditNextCodePoint(text, i);
        if (next <= i) {
            break;
        }
        i = next;
        ++count;
    }
    return count;
}

} // namespace

void UITextField::setError(bool error)
{
    if (_bError == error) {
        return;
    }
    _bError = error;
    invalidateProperty(EUIPropertyImpact::Paint);
}

void UITextField::setSecureDisplay(bool secure)
{
    if (_bSecureDisplay == secure) {
        return;
    }
    _bSecureDisplay = secure;
    // No selection is seeded here: the builder hands the field a value while nobody is
    // editing it, and a live selection would paint a highlight over the mask before the
    // user ever touched the field. Focus and pointer presses select the whole value.
    //
    // The mask and the real text have different widths, so both the arrange pass
    // (measure) and the paint pass consume the projection.
    invalidateProperty(EUIPropertyImpact::Layout);
}

std::string UITextField::displayText() const
{
    if (!_bSecureDisplay) {
        return _text;
    }
    const size_t glyphs = codePointCount(_text);
    std::string  masked;
    masked.reserve(glyphs * kSecureGlyphBytes);
    for (size_t g = 0; g < glyphs; ++g) {
        masked.append(kSecureGlyph);
    }
    return masked;
}

void UITextField::keepWholeValueSelected()
{
    if (_edit.anchor == 0 && _edit.caret == _text.size()) {
        return;
    }
    _edit.anchor = 0;
    _edit.caret  = _text.size();
    invalidateProperty(EUIPropertyImpact::Paint);
}

size_t UITextField::toDisplayIndex(size_t realByte) const
{
    realByte = std::min(realByte, _text.size());
    if (!_bSecureDisplay) {
        return realByte;
    }
    size_t glyphs = 0;
    for (size_t i = 0; i < realByte;) {
        const size_t next = textEditNextCodePoint(_text, i);
        if (next <= i) {
            break;
        }
        i = next;
        ++glyphs;
    }
    return glyphs * kSecureGlyphBytes;
}

size_t UITextField::toRealIndex(size_t displayByte) const
{
    if (!_bSecureDisplay) {
        return std::min(displayByte, _text.size());
    }
    // The display run is uniform, so a display offset that lands mid-glyph means
    // "caret after that glyph" - floor is the right rounding for a hit test.
    const size_t glyphs = displayByte / kSecureGlyphBytes;
    size_t       real   = 0;
    for (size_t g = 0; g < glyphs && real < _text.size(); ++g) {
        real = textEditNextCodePoint(_text, real);
    }
    return real;
}

FTextEditState UITextField::displayEditState() const
{
    FTextEditState display;
    if (!_bSecureDisplay) {
        return _edit;
    }
    display.anchor = toDisplayIndex(_edit.anchor);
    display.caret  = toDisplayIndex(_edit.caret);
    return display;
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

    // Paint and measure read the projection; every offset that leaves this
    // function (caret, selection, edits, commit payload) stays on the real text.
    const std::string    display     = displayText();
    const FTextEditState displayEdit = displayEditState();

    const Rect2D inner = textInnerRect();
    const float fieldW      = inner.extent.x;
    const float caretOffset = font->measureText(display.substr(0, displayEdit.caret));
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
        const std::string painted = ellipsizeText(display, font, fieldW);
        if (painted != display) {
            builder.addText(inner, painted, style.textColor, font, EWidgetAlignH::Left,
                            EWidgetAlignV::Center);
            builder.popClip();
            return;
        }
    }
    textEditPaint(builder,
                  inner,
                  display,
                  displayEdit,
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
    return {font->measureText(displayText()) + pad.x * 2.0f, font->lineHeight + pad.y * 2.0f};
}

void UITextField::onFocusGained(bool /*bFromKeyboard*/)
{
    _bFocused = true;
    if (_bSecureDisplay) {
        // A masked value is edited as a whole: the buffer stays fully selected, so
        // the first character or paste replaces it instead of splicing into it.
        keepWholeValueSelected();
    }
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
        // Secure fields report what they draw: a diagnostics dump is a file, and a
        // dump is not a reason to spell a secret out.
        {"text", displayText()},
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
        if (_bSecureDisplay) {
            // Masked value: refuse copy/cut (it must not reach the clipboard) and
            // ignore caret navigation (an invisible caret inside a secret only
            // produces a spliced value). Enter above still commits the real text.
            const bool bPrimary = keyEvent.isPrimaryModifierPressed() && !keyEvent.isAltPressed() &&
                                  !keyEvent.isShiftPressed();
            if (bPrimary && (keyEvent._keyCode == EKey::K_C || keyEvent._keyCode == EKey::K_X)) {
                return true;
            }
            switch (keyEvent._keyCode) {
            case EKey::Left:
            case EKey::Right:
            case EKey::Home:
            case EKey::End:
                return true;
            default:
                break;
            }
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
        if (_bSecureDisplay) {
            // No caret placement and no drag selection inside a mask: the value is
            // edited as a whole, which is also what the field promises on screen.
            keepWholeValueSelected();
            _bDragSelect = false;
        } else {
            placeCaretAt(ctx.logicalPoint, false);
            _bDragSelect = true;
        }
        if (WidgetTree* tree = getTree()) {
            tree->setFocus(this);
            tree->setPointerCapture(this);
        }
        return true;
    }

    if (eventType == EEvent::MouseMoved && (_bDragSelect || ctx.bViaCapture)) {
        if (_bSecureDisplay) {
            return true;   // no drag selection inside a mask
        }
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
    // Hit-test the painted run, then map the offset back onto the real buffer's
    // code-point boundaries - the caret must never point into the mask string.
    const std::string display = displayText();
    const size_t      displayIndex =
        textEditHitIndex(display, font, textInnerRect(), logicalPoint.x, EWidgetAlignH::Left, _scrollX);
    _edit.setCaret(toRealIndex(displayIndex), bExtendSelection);
    invalidateProperty(EUIPropertyImpact::Paint);
}

} // namespace ya
