#pragma once

#include "GUI/Binding/Reactive.h"
#include "GUI/Layout/UILayoutTypes.h"
#include "GUI/Widgets/TextOverflow.h"
#include "GUI/Widgets/Style.h"
#include "GUI/Widgets/Theme.h"
#include "GUI/Widgets/UIElement.h"

#include <memory>
#include <optional>

namespace ya
{

struct Font;

/// Text element rendered through the font atlas.
struct YA_GUI_API UIText : public UIElement, public UIStyledWidget<UIText, FTextStyle>
{
    YA_REFLECT_BEGIN(UIText, UIElement)
    YA_REFLECT_FIELD(_text, .instanceEditable())
    YA_REFLECT_FIELD(_fontSize, .instanceEditable())
    YA_REFLECT_FIELD(_color, .instanceEditable())
    YA_REFLECT_FIELD(_hAlign, .instanceEditable())
    YA_REFLECT_FIELD(_vAlign, .instanceEditable())
    YA_REFLECT_FIELD(_bWrap, .instanceEditable())
    YA_REFLECT_FIELD(_maxWrapWidth, .instanceEditable())
    YA_REFLECT_FIELD(_overflow, .instanceEditable())
    YA_REFLECT_END()

    YA_GUI_AUTHORED_STYLE_IO(FTextStyle)

    explicit UIText(std::string name = "Text") : UIElement(std::move(name), "text") {}

    [[nodiscard]] type_index_t getTypeIndex() const override { return ya::type_index_v<UIText>; }

    // Runtime mutable text (GI-202): presenters/status log update this per
    // frame, so it is a protected backing field with a changed-only setter
    // and a getter.
  protected:
    std::string _text = "Text";
  public:
    // Authoring-only (GI-202 exception list): base values set once at
    // construction/deserialization; fontSize/color are overridable at runtime
    // (via a mounted theme for un-authored text). To be encapsulated when
    // they gain a setter.
    uint32_t      _fontSize = 16;
    glm::vec4     _color    = {1.0f, 1.0f, 1.0f, 1.0f};
    /// Two colour slots: an author's fixed choice and an owner's pushed state
    /// colour. They must not share a variable, or a button's next hover silently
    /// overwrites the author. Priority: local > inherited > family.
    std::optional<glm::vec4> _localTextColor{};
    std::optional<glm::vec4> _inheritedTextColor{};
    EWidgetAlignH _hAlign   = EWidgetAlignH::Left;
    EWidgetAlignV _vAlign   = EWidgetAlignV::Top;
    /// Opt-in: draw the resolved style's fillColor as the text background
    /// (padded by the style's padding). Off by default — plain labels must
    /// stay transparent so existing UI is unaffected. Useful for themed
    /// badge/chip labels driven by a UIStyleSet.
    bool _bFillBackground = false;
    /// Opt-in word/character wrapping (editor-parity P6): when true the
    /// text breaks onto multiple lines so it never exceeds `_maxWrapWidth`
    /// (0 = use the arranged rect width). Wrapped text is painted line by
    /// line and the desired height grows with the line count.
    bool  _bWrap         = false;
    float _maxWrapWidth  = 0.0f;
    /// Single-line overflow policy. Default Clip keeps every existing screen byte-identical;
    /// an editor label that must not read as corrupted opts into Ellipsis. Ignored while
    /// `_bWrap` is on (wrapped text grows instead of truncating).
    ETextOverflow _overflow = ETextOverflow::Clip;

    /// Changed-only text setter (GI-105): AutoSize text re-measures (Layout)
    /// on a content change; fixed-size text only repaints.
    void setText(const std::string& value)
    {
        if (_text == value) {
            return;
        }
        _text = value;
        invalidateProperty(isAutoSizeActive() ? EUIPropertyImpact::Layout : EUIPropertyImpact::Paint);
    }
    void setFontSize(uint32_t value)
    {
        if (_fontSize == value) {
            return;
        }
        _fontSize = value;
        setStyleField("fontSize", value, isAutoSizeActive() ? EUIPropertyImpact::Layout : EUIPropertyImpact::Paint);
    }
    /// Opt this text into a registered font family (see FTextStyle::fontFamily).
    /// Empty restores the engine UI face. Layout vs paint follows the same rule
    /// as fontSize: a family carries its own metrics, so AutoSize text has to
    /// re-measure while fixed-size text only repaints.
    void setFontFamily(const std::string& value)
    {
        // No local "unchanged?" check: setStyleField already compares the
        // serialized field and returns early, and asking resolvedStyle() here
        // would touch the resolve cache from a plain setter.
        setStyleField("fontFamily", value,
                      isAutoSizeActive() ? EUIPropertyImpact::Layout : EUIPropertyImpact::Paint);
    }
    /// Overlay textColor + fillColor (badge) on the theme; other FTextStyle
    /// fields inherit. Keeps `_color` in sync for getColor / GI-202. Paint-only
    /// so presenters can recolor every frame without a layout pass.
    void setColor(const glm::vec4& value)
    {
        if (_color == value) {
            return;
        }
        _color = value;
        setStyleField("textColor", value, EUIPropertyImpact::Paint);
        setStyleField("fillColor", FBrush::solid(value), EUIPropertyImpact::Paint);
    }
    /// A colour this text always paints, whatever its owner does to it.
    void setTextColor(const glm::vec4& color)
    {
        if (_localTextColor && *_localTextColor == color) {
            return;
        }
        _localTextColor = color;
        invalidateProperty(EUIPropertyImpact::Paint);
    }
    /// Drop the local colour: paint falls back to inherited, then family.
    void clearTextColor()
    {
        if (!_localTextColor) {
            return;
        }
        _localTextColor.reset();
        invalidateProperty(EUIPropertyImpact::Paint);
    }
    [[nodiscard]] bool hasLocalTextColor() const { return _localTextColor.has_value(); }
    [[nodiscard]] bool hasInheritedTextColor() const { return _inheritedTextColor.has_value(); }
    [[nodiscard]] glm::vec4 effectiveTextColor(const glm::vec4& familyColor) const
    {
        return _localTextColor ? *_localTextColor
                               : (_inheritedTextColor ? *_inheritedTextColor : familyColor);
    }
    void onInheritedTextColor(std::optional<glm::vec4> color) override
    {
        if (_inheritedTextColor == color) {
            return;
        }
        _inheritedTextColor = color;
        // A label with a local colour still needs no repaint: its pixels do not
        // change. Skipping the invalidation keeps a hovered button from dirtying
        // labels it cannot affect.
        if (!_localTextColor) {
            invalidateProperty(EUIPropertyImpact::Paint);
        }
    }
    [[nodiscard]] const std::string& getText() const { return _text; }

    /// Presentation-only truncation policy (see ETextOverflow). Paint-only: shortening the
    /// painted string never changes the value, the measured size, or getText().
    void setOverflow(ETextOverflow value)
    {
        if (_overflow == value) {
            return;
        }
        _overflow = value;
        invalidateProperty(EUIPropertyImpact::Paint);
    }
    [[nodiscard]] ETextOverflow getOverflow() const { return _overflow; }

    // SizeToContent is controlled by the parent-owned slot; this widget only
    // reports intrinsic text size.

    /// Reactive text binding. When set, paint reads the reactive value (and
    /// records the dependency); set() on the reactive marks this text dirty.
    void bindText(std::shared_ptr<Reactive<std::string>> ref) { _textBinding = std::move(ref); }
    [[nodiscard]] const std::string& resolvedText(ReactiveBase::EDirtyLevel level = ReactiveBase::EDirtyLevel::Paint) const
    {
        return _textBinding ? _textBinding->get(level) : _text;
    }

    /// Resolved text style cache: sparse patch overlay on the theme, with
    /// `_fontSize` / `_color` as the no-theme fallback for fields the patch
    /// does not author. Paint/layout read the cached dense result.
    [[nodiscard]] const FTextStyle& resolvedStyle(ReactiveBase::EDirtyLevel level = ReactiveBase::EDirtyLevel::Paint,
                                                  bool bTrackDependencies = true) const;

    void paintSelf(UIFrameBuilder& builder) override;
    void appendRuntimeDiagnostics(nlohmann::json& node, const WidgetTree& tree) const override;
    [[nodiscard]] glm::vec2 computeDesiredSize() const override;
    [[nodiscard]] glm::vec2 computeIntrinsicSize() const override;

    /// Greedy wrap: break `text` into lines no wider than `maxWidth`
    /// (measured px). Breaks at whitespace when possible, falls back to
    /// hard character breaks for long tokens (CJK-safe).
    [[nodiscard]] static std::vector<std::string> wrapText(const std::string& text,
                                                           const std::shared_ptr<Font>& font,
                                                           float maxWidth);

  private:
    std::shared_ptr<Reactive<std::string>> _textBinding;
};

} // namespace ya
