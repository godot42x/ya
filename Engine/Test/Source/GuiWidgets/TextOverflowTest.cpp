// Framework capabilities the Inspector redesign rests on, both ADDITIVE:
//
//   ETextOverflow   Clip (default: every existing screen keeps its pixels) vs Ellipsis
//                   (presentation only - the painted string is shortened, the value is not).
//   FExpanderStyle  headerHeight / indent as style data, so a family can make a header taller
//                   without depending on the order someone poked the widget's fields.
//
// The two clauses the design review asked for live here: the Clip control is pixel-identical
// (same painted string, same rect), and an ellipsized UITextField still reports its full text.

#include "GUI/Layout/UICanvasLayout.h"
#include "GUI/Widgets/Controls/Expander.h"
#include "GUI/Widgets/Controls/Text.h"
#include "GUI/Widgets/Controls/TextField.h"
#include "GUI/Widgets/Theme.h"
#include "GUI/Widgets/UIFrameSnapshot.h"
#include "GUI/Widgets/WidgetTree.h"
#include "Render/Resources/FontManager.h"

#include <gtest/gtest.h>

namespace ya
{
namespace
{

/// Atlas-free font with a known advance, so "does it fit" is arithmetic instead of a guess.
/// U+2026 is included because the ellipsis is measured like any other glyph.
std::shared_ptr<Font> makeProbeFont(float fontSize, float advancePerChar)
{
    auto font        = std::make_shared<Font>();
    font->fontSize   = fontSize;
    font->lineHeight = fontSize * 1.25f;
    font->ascent     = fontSize;
    font->descent    = fontSize * 0.25f;
    auto addGlyph    = [&](uint32_t cp) {
        Character ch;
        ch.size       = {static_cast<int>(advancePerChar), static_cast<int>(fontSize)};
        ch.bearing    = {0, 0};
        ch.advance    = {advancePerChar, 0.0f};
        ch.designSize = static_cast<uint32_t>(fontSize);
        font->characters[cp] = ch;
    };
    for (uint32_t cp = 32; cp < 127; ++cp) {
        addGlyph(cp);
    }
    addGlyph(0x2026);
    return font;
}

constexpr float kAdvance  = 8.0f;
constexpr float kFontSize = 16.0f;
const std::string kLong   = "ABCDEFGHIJKLMNOPQRST"; // 20 glyphs * 8 = 160pt
const char*       kEllipsis = "\xE2\x80\xA6";

const UIFrameDrawItem* findText(const UIFrameSnapshot& snapshot)
{
    for (const UIFrameDrawItem& item : snapshot.items) {
        if (item.kind == UIFrameDrawItem::EKind::Text) {
            return &item;
        }
    }
    return nullptr;
}

} // namespace

TEST(TextOverflowTest, DefaultClipPaintsTheWholeString)
{
    const FName family("OverflowProbeClip");
    FontManager::get()->registerFont(family, static_cast<uint32_t>(kFontSize),
                                     makeProbeFont(kFontSize, kAdvance));

    WidgetTree tree({.width = 400, .height = 300});
    auto       text = std::make_shared<UIText>("Label");
    text->setText(kLong);
    text->setFontSize(static_cast<uint32_t>(kFontSize));
    text->setFontFamily(family.toString());
    FCanvasSlotArgs slot;
    slot.offset    = {0.0f, 0.0f};
    slot.fixedSize = {80.0f, 24.0f}; // narrower than the text: it has to be cut somewhere
    (void)tree.attachToLayer(WidgetTree::ELayer::Content, text, slot);

    const UIFrameSnapshot  snapshot = tree.buildSnapshot(UIFrameBuildContext{});
    const UIFrameDrawItem* drawn    = findText(snapshot);
    ASSERT_NE(drawn, nullptr);

    // Clip is the historical behaviour: the widget hands the painter the WHOLE string (the draw
    // item is measured at its natural width, 20 * 8 = 160, i.e. wider than the 80pt slot) and the
    // clip hides the overflow. Nothing is rewritten here, and the arranged rect is untouched.
    EXPECT_EQ(drawn->text, kLong);
    EXPECT_EQ(text->getText(), kLong);
    EXPECT_FLOAT_EQ(drawn->size.x, 160.0f);
    EXPECT_FLOAT_EQ(text->_layoutRect.extent.x, 80.0f);
}

TEST(TextOverflowTest, EllipsisShortensOnlyThePaintedString)
{
    const FName family("OverflowProbeEllipsis");
    FontManager::get()->registerFont(family, static_cast<uint32_t>(kFontSize),
                                     makeProbeFont(kFontSize, kAdvance));

    WidgetTree tree({.width = 400, .height = 300});
    auto       text = std::make_shared<UIText>("Label");
    text->setText(kLong);
    text->setFontSize(static_cast<uint32_t>(kFontSize));
    text->setFontFamily(family.toString());
    text->setOverflow(ETextOverflow::Ellipsis);
    FCanvasSlotArgs slot;
    slot.offset    = {0.0f, 0.0f};
    slot.fixedSize = {80.0f, 24.0f};
    (void)tree.attachToLayer(WidgetTree::ELayer::Content, text, slot);

    const UIFrameSnapshot  snapshot = tree.buildSnapshot(UIFrameBuildContext{});
    const UIFrameDrawItem* drawn    = findText(snapshot);
    ASSERT_NE(drawn, nullptr);

    EXPECT_NE(drawn->text, kLong);
    EXPECT_NE(drawn->text.size(), 0u);
    // A cut value must announce itself: one ellipsis at the end, and a strict prefix before it.
    ASSERT_GE(drawn->text.size(), 3u);
    EXPECT_EQ(drawn->text.substr(drawn->text.size() - 3), kEllipsis);
    EXPECT_EQ(kLong.substr(0, drawn->text.size() - 3), drawn->text.substr(0, drawn->text.size() - 3));
    // The painted run fits the slot now: that is the point of ellipsis (the cut is visible and
    // honest instead of hidden by a scissor).
    EXPECT_LE(drawn->size.x, 80.0f + 0.01f);
    // The value never changes: only the presentation does.
    EXPECT_EQ(text->getText(), kLong);
}

TEST(TextOverflowTest, EllipsisOnATextThatFitsIsIdenticalToClip)
{
    const FName family("OverflowProbeFits");
    FontManager::get()->registerFont(family, static_cast<uint32_t>(kFontSize),
                                     makeProbeFont(kFontSize, kAdvance));

    WidgetTree tree({.width = 400, .height = 300});
    auto       text = std::make_shared<UIText>("Label");
    text->setText("AB"); // 16pt of text in an 80pt rect
    text->setFontSize(static_cast<uint32_t>(kFontSize));
    text->setFontFamily(family.toString());
    text->setOverflow(ETextOverflow::Ellipsis);
    FCanvasSlotArgs slot;
    slot.offset    = {0.0f, 0.0f};
    slot.fixedSize = {80.0f, 24.0f};
    (void)tree.attachToLayer(WidgetTree::ELayer::Content, text, slot);

    const UIFrameSnapshot  snapshot = tree.buildSnapshot(UIFrameBuildContext{});
    const UIFrameDrawItem* drawn    = findText(snapshot);
    ASSERT_NE(drawn, nullptr);
    // Asking for ellipsis must not decorate a value that fits: no "AB...", just "AB".
    EXPECT_EQ(drawn->text, "AB");
}

TEST(TextOverflowTest, TextFieldEllipsisKeepsTheBufferWhole)
{
    // The field resolves the runtime default face (it is an input, not a label), so the probe
    // goes in under that name at a size no other suite uses.
    constexpr uint32_t kFieldSize = 27;
    FontManager::get()->registerFont(DEFAULT_RUNTIME_FONT_NAME, kFieldSize,
                                     makeProbeFont(static_cast<float>(kFieldSize), kAdvance));

    WidgetTree tree({.width = 400, .height = 300});
    auto       field = std::make_shared<UITextField>("Path");
    field->_fontSize = kFieldSize;
    field->setText("Engine/ThirdParty/Vulkan-Samples/Textures/albedo.ktx2");
    field->setOverflow(ETextOverflow::Ellipsis);
    FCanvasSlotArgs slot;
    slot.offset    = {0.0f, 0.0f};
    slot.fixedSize = {120.0f, 22.0f};
    (void)tree.attachToLayer(WidgetTree::ELayer::Content, field, slot);

    const std::string full = field->getText();
    const UIFrameSnapshot  snapshot = tree.buildSnapshot(UIFrameBuildContext{});
    const UIFrameDrawItem* drawn    = findText(snapshot);
    ASSERT_NE(drawn, nullptr);

    EXPECT_NE(drawn->text, full);
    ASSERT_GE(drawn->text.size(), 3u);
    EXPECT_EQ(drawn->text.substr(drawn->text.size() - 3), kEllipsis);
    // The clause that matters: truncation is PRESENTATION. The buffer, the commit payload and
    // every consumer of getText() still see the whole path.
    EXPECT_EQ(field->getText(), full);
}

TEST(TextOverflowTest, FocusedTextFieldPaintsTheRealString)
{
    constexpr uint32_t kFieldSize = 29;
    FontManager::get()->registerFont(DEFAULT_RUNTIME_FONT_NAME, kFieldSize,
                                     makeProbeFont(static_cast<float>(kFieldSize), kAdvance));

    WidgetTree tree({.width = 400, .height = 300});
    auto       field = std::make_shared<UITextField>("Path");
    field->_fontSize = kFieldSize;
    const std::string full = "Engine/ThirdParty/Vulkan-Samples/Textures/albedo.ktx2";
    field->setText(full);
    field->setOverflow(ETextOverflow::Ellipsis);
    FCanvasSlotArgs slot;
    slot.offset    = {0.0f, 0.0f};
    slot.fixedSize = {120.0f, 22.0f};
    (void)tree.attachToLayer(WidgetTree::ELayer::Content, field, slot);
    tree.setFocus(field.get());

    const UIFrameSnapshot  snapshot = tree.buildSnapshot(UIFrameBuildContext{});
    const UIFrameDrawItem* drawn    = findText(snapshot);
    ASSERT_NE(drawn, nullptr);
    // While editing, the caret has to sit on real glyphs: no ellipsis, the buffer is painted.
    EXPECT_EQ(drawn->text, full);
    EXPECT_EQ(field->getText(), full);
}

TEST(TextOverflowTest, ExpanderHeaderHeightComesFromTheStyle)
{
    WidgetTree tree({.width = 400, .height = 300});

    // "editor." is stripped by the style catalog, so this is the known family "expander.header"
    // with editor geometry on it - the same shape the Inspector uses for its own header family.
    auto theme = std::make_shared<UITheme>();
    FExpanderStyle inspector;
    inspector.headerHeight = 26.0f;
    inspector.indent       = 4.0f;

    theme->define<FExpanderStyle>("expander.header", inspector);
    tree.setTheme(theme.get());

    auto expander = std::make_shared<UIExpander>("Section");
    FCanvasSlotArgs slot;
    slot.offset    = {0.0f, 0.0f};
    slot.fixedSize = {200.0f, 120.0f};
    (void)tree.attachToLayer(WidgetTree::ELayer::Content, expander, slot);

    // The order that used to break: setFramed() rewrites the key and the geometry, so a style
    // applied afterwards has to win. Before this change the only way was poking _headerHeight.
    expander->setFramed(true);
    expander->setStyleKey("expander.header");

    EXPECT_FLOAT_EQ(expander->_headerHeight, 26.0f);
    EXPECT_FLOAT_EQ(expander->_indent, 4.0f);
}

TEST(TextOverflowTest, ExpanderKeepsFramedDefaultsWhenTheStyleIsSilent)
{
    auto expander = std::make_shared<UIExpander>("Section");
    expander->setFramed(true);
    // A family that says nothing about geometry must keep the framed default, not inherit 0.
    EXPECT_FLOAT_EQ(expander->_headerHeight, 24.0f);
    EXPECT_FLOAT_EQ(expander->_indent, 0.0f);

    expander->setFramed(false);
    EXPECT_FLOAT_EQ(expander->_headerHeight, 22.0f);
    EXPECT_FLOAT_EQ(expander->_indent, 16.0f);
}

} // namespace ya
