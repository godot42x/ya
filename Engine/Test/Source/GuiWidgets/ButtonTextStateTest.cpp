// Per-state button ink and the text colour priority chain.

#include "GUI/Layout/UICanvasLayout.h"
#include "GUI/Widgets/Controls/Button.h"
#include "GUI/Widgets/Controls/Text.h"
#include "GUI/Widgets/Style.h"
#include "GUI/Widgets/Theme.h"
#include "GUI/Widgets/UIFrameSnapshot.h"
#include "GUI/Widgets/WidgetTree.h"
#include "Render/Resources/FontManager.h"

#include <gtest/gtest.h>

#include <cstdint>

namespace ya
{
namespace
{

constexpr uint32_t kLabelFontSize = 23;

void ensureProbeFont()
{
    auto font        = std::make_shared<Font>();
    font->fontSize   = static_cast<float>(kLabelFontSize);
    font->lineHeight = font->fontSize * 1.25f;
    font->ascent     = font->fontSize;
    font->descent    = font->fontSize * 0.25f;
    for (uint32_t cp = 32; cp < 127; ++cp) {
        Character ch;
        ch.size       = {8, static_cast<int>(font->fontSize)};
        ch.bearing    = {0, 0};
        ch.advance    = {8.0f, 0.0f};
        ch.designSize = kLabelFontSize;
        font->characters[cp] = ch;
    }
    FontManager::get()->registerFont(DEFAULT_RUNTIME_FONT_NAME, kLabelFontSize, font);
}

WidgetEventContext pointAt(float x, float y)
{
    WidgetEventContext ctx;
    ctx.logicalPoint = {x, y};
    return ctx;
}

const glm::vec4 kRestInk     = {0.10f, 0.11f, 0.13f, 1.0f};
const glm::vec4 kHoverInk    = {0.88f, 0.42f, 0.42f, 1.0f};
const glm::vec4 kPressedInk  = {0.70f, 0.20f, 0.20f, 1.0f};
const glm::vec4 kDisabledInk = {0.45f, 0.47f, 0.50f, 1.0f};
const glm::vec4 kFamilyInk   = {0.72f, 0.75f, 0.80f, 1.0f};
const glm::vec4 kLocalInk    = {0.30f, 0.80f, 0.60f, 1.0f};

const UIFrameDrawItem* findText(const UIFrameSnapshot& snapshot)
{
    for (const UIFrameDrawItem& item : snapshot.items) {
        if (item.kind == UIFrameDrawItem::EKind::Text) {
            return &item;
        }
    }
    return nullptr;
}

std::shared_ptr<UIButton> makeLabeledButton(WidgetTree& tree, const std::string& name, bool bBind = true)
{
    auto button = std::make_shared<UIButton>(name);
    ensureProbeFont();
    auto label = std::make_shared<UIText>(name + "_Label");
    label->setText("Remove");
    label->setFontSize(kLabelFontSize);

    button->addChild(label);
    if (bBind) {
        button->bindLabel(label);
    }
    FCanvasSlotArgs slot;
    slot.offset    = {0.0f, 0.0f};
    slot.fixedSize = {80.0f, 22.0f};
    (void)tree.attachToLayer(WidgetTree::ELayer::Content, button, slot);
    return button;
}

glm::vec4 labelInk(WidgetTree& tree)
{
    const UIFrameSnapshot  snapshot = tree.buildSnapshot(UIFrameBuildContext{});
    const UIFrameDrawItem* drawn    = findText(snapshot);
    EXPECT_NE(drawn, nullptr);
    return drawn ? drawn->color : glm::vec4(0.0f);
}

} // namespace

TEST(ButtonTextStateTest, DefaultsLeaveTheLabelColourExactlyAsBefore)
{
    auto theme = std::make_shared<UITheme>();
    FButtonStyle style;
    style.textColor = kRestInk;
    theme->define<FButtonStyle>("button", style);

    WidgetTree tree({.width = 300, .height = 200});
    tree.setTheme(theme.get());
    auto button = makeLabeledButton(tree, "Plain");
    tree.layout();

    EXPECT_EQ(labelInk(tree), kRestInk);

    (void)tree.dispatchEvent(MouseMoveEvent(20.0f, 10.0f), pointAt(20.0f, 10.0f));
    EXPECT_EQ(labelInk(tree), kRestInk);
}

TEST(ButtonTextStateTest, HoverInkAppliesAndRestoresWhenThePointerLeaves)
{
    auto theme = std::make_shared<UITheme>();
    FButtonStyle style;
    style.textColor      = kRestInk;
    style.hoverTextColor = kHoverInk;
    theme->define<FButtonStyle>("button", style);

    WidgetTree tree({.width = 300, .height = 200});
    tree.setTheme(theme.get());
    auto button = makeLabeledButton(tree, "Destructive");
    tree.layout();

    EXPECT_EQ(labelInk(tree), kRestInk);

    (void)tree.dispatchEvent(MouseMoveEvent(20.0f, 10.0f), pointAt(20.0f, 10.0f));
    EXPECT_EQ(labelInk(tree), kHoverInk);

    (void)tree.dispatchEvent(MouseMoveEvent(250.0f, 150.0f), pointAt(250.0f, 150.0f));
    EXPECT_EQ(labelInk(tree), kRestInk);
}

TEST(ButtonTextStateTest, DisabledInkWinsOverHoverAndPressed)
{
    auto theme = std::make_shared<UITheme>();
    FButtonStyle style;
    style.textColor         = kRestInk;
    style.hoverTextColor    = kHoverInk;
    style.pressedTextColor  = kPressedInk;
    style.disabledTextColor = kDisabledInk;
    theme->define<FButtonStyle>("button", style);

    WidgetTree tree({.width = 300, .height = 200});
    tree.setTheme(theme.get());
    auto button = makeLabeledButton(tree, "Disabled");
    tree.layout();
    button->setEnabled(false);

    (void)tree.dispatchEvent(MouseMoveEvent(20.0f, 10.0f), pointAt(20.0f, 10.0f));
    EXPECT_EQ(labelInk(tree), kDisabledInk);
}

TEST(ButtonTextStateTest, PressedInkAppliesWhileThePointerIsDown)
{
    auto theme = std::make_shared<UITheme>();
    FButtonStyle style;
    style.textColor        = kRestInk;
    style.hoverTextColor   = kHoverInk;
    style.pressedTextColor = kPressedInk;
    theme->define<FButtonStyle>("button", style);

    WidgetTree tree({.width = 300, .height = 200});
    tree.setTheme(theme.get());
    auto button = makeLabeledButton(tree, "Pressable");
    tree.layout();

    (void)tree.dispatchEvent(MouseMoveEvent(20.0f, 10.0f), pointAt(20.0f, 10.0f));
    EXPECT_EQ(labelInk(tree), kHoverInk);

    (void)tree.dispatchEvent(MouseButtonPressedEvent(EMouse::Left), pointAt(20.0f, 10.0f));
    EXPECT_EQ(labelInk(tree), kPressedInk);

    (void)tree.dispatchEvent(MouseButtonReleasedEvent(EMouse::Left), pointAt(20.0f, 10.0f));
    EXPECT_EQ(labelInk(tree), kHoverInk);
}

TEST(ButtonTextStateTest, ExplicitColourOverridesTheFamilyAndClearingRestoresIt)
{
    auto theme = std::make_shared<UITheme>();
    FTextStyle textFamily;
    textFamily.textColor = kFamilyInk;
    theme->define<FTextStyle>("text", textFamily);

    WidgetTree tree({.width = 300, .height = 200});
    tree.setTheme(theme.get());
    ensureProbeFont();
    auto label = std::make_shared<UIText>("Loose");
    label->setText("Remove");
    label->setFontSize(kLabelFontSize);
    label->setStyleKey("text");
    FCanvasSlotArgs slot;
    slot.offset    = {0.0f, 0.0f};
    slot.fixedSize = {80.0f, 22.0f};
    (void)tree.attachToLayer(WidgetTree::ELayer::Content, label, slot);
    tree.layout();

    EXPECT_FALSE(label->hasLocalTextColor());
    EXPECT_EQ(labelInk(tree), kFamilyInk);

    label->setTextColor(kHoverInk);
    EXPECT_TRUE(label->hasLocalTextColor());
    EXPECT_EQ(labelInk(tree), kHoverInk);

    label->clearTextColor();
    EXPECT_FALSE(label->hasLocalTextColor());
    EXPECT_EQ(labelInk(tree), kFamilyInk);
}

TEST(ButtonTextStateTest, UnboundLabelInsideAButtonKeepsItsOwnFamilyColour)
{
    auto theme = std::make_shared<UITheme>();
    FButtonStyle buttonStyle;
    buttonStyle.textColor      = kRestInk;
    buttonStyle.hoverTextColor = kHoverInk;
    theme->define<FButtonStyle>("button", buttonStyle);
    FTextStyle textFamily;
    textFamily.textColor = kFamilyInk;
    theme->define<FTextStyle>("text", textFamily);

    WidgetTree tree({.width = 300, .height = 200});
    tree.setTheme(theme.get());
    auto button = makeLabeledButton(tree, "Unbound", /*bBind=*/false);
    tree.layout();

    EXPECT_EQ(button->getBoundLabel(), nullptr);
    EXPECT_EQ(labelInk(tree), kFamilyInk);

    (void)tree.dispatchEvent(MouseMoveEvent(20.0f, 10.0f), pointAt(20.0f, 10.0f));
    EXPECT_EQ(labelInk(tree), kFamilyInk);

    (void)tree.dispatchEvent(MouseButtonPressedEvent(EMouse::Left), pointAt(20.0f, 10.0f));
    EXPECT_EQ(labelInk(tree), kFamilyInk);
}

TEST(ButtonTextStateTest, LocalColourOutranksTheButtonsPush)
{
    auto theme = std::make_shared<UITheme>();
    FButtonStyle buttonStyle;
    buttonStyle.textColor         = kRestInk;
    buttonStyle.hoverTextColor    = kHoverInk;
    buttonStyle.pressedTextColor  = kPressedInk;
    buttonStyle.disabledTextColor = kDisabledInk;
    theme->define<FButtonStyle>("button", buttonStyle);

    WidgetTree tree({.width = 300, .height = 200});
    tree.setTheme(theme.get());
    auto button = makeLabeledButton(tree, "Fixed");
    auto* text  = dynamic_cast<UIText*>(button->getChildren().front().get());
    ASSERT_NE(text, nullptr);
    text->setTextColor(kLocalInk);
    tree.layout();

    EXPECT_EQ(labelInk(tree), kLocalInk);

    (void)tree.dispatchEvent(MouseMoveEvent(20.0f, 10.0f), pointAt(20.0f, 10.0f));
    EXPECT_EQ(labelInk(tree), kLocalInk);

    (void)tree.dispatchEvent(MouseButtonPressedEvent(EMouse::Left), pointAt(20.0f, 10.0f));
    EXPECT_EQ(labelInk(tree), kLocalInk);

    (void)tree.dispatchEvent(MouseButtonReleasedEvent(EMouse::Left), pointAt(20.0f, 10.0f));
    button->setEnabled(false);
    EXPECT_EQ(labelInk(tree), kLocalInk);
}

TEST(ButtonTextStateTest, ClearingLocalFallsBackToTheInheritedPushThenToFamily)
{
    auto theme = std::make_shared<UITheme>();
    FButtonStyle buttonStyle;
    buttonStyle.textColor      = kRestInk;
    buttonStyle.hoverTextColor = kHoverInk;
    theme->define<FButtonStyle>("button", buttonStyle);
    FTextStyle textFamily;
    textFamily.textColor = kFamilyInk;
    theme->define<FTextStyle>("text", textFamily);

    WidgetTree tree({.width = 300, .height = 200});
    tree.setTheme(theme.get());
    auto button = makeLabeledButton(tree, "Fallback");
    auto* text  = dynamic_cast<UIText*>(button->getChildren().front().get());
    ASSERT_NE(text, nullptr);
    tree.layout();

    text->setTextColor(kLocalInk);
    EXPECT_EQ(labelInk(tree), kLocalInk);
    text->clearTextColor();
    EXPECT_EQ(labelInk(tree), kRestInk);

    button->setLabelInkFromState(false);
    EXPECT_EQ(labelInk(tree), kFamilyInk);
}

TEST(ButtonTextStateTest, BindingWithInkFromStateOffPushesNothing)
{
    auto theme = std::make_shared<UITheme>();
    FButtonStyle buttonStyle;
    buttonStyle.textColor         = kRestInk;
    buttonStyle.hoverTextColor    = kHoverInk;
    buttonStyle.pressedTextColor  = kPressedInk;
    buttonStyle.disabledTextColor = kDisabledInk;
    theme->define<FButtonStyle>("button", buttonStyle);
    FTextStyle textFamily;
    textFamily.textColor = kFamilyInk;
    theme->define<FTextStyle>("text", textFamily);

    WidgetTree tree({.width = 300, .height = 200});
    tree.setTheme(theme.get());
    auto button = makeLabeledButton(tree, "Detached", /*bBind=*/true);
    button->setLabelInkFromState(false);
    tree.layout();

    EXPECT_EQ(labelInk(tree), kFamilyInk);

    (void)tree.dispatchEvent(MouseMoveEvent(20.0f, 10.0f), pointAt(20.0f, 10.0f));
    EXPECT_EQ(labelInk(tree), kFamilyInk);

    (void)tree.dispatchEvent(MouseButtonPressedEvent(EMouse::Left), pointAt(20.0f, 10.0f));
    EXPECT_EQ(labelInk(tree), kFamilyInk);

    (void)tree.dispatchEvent(MouseButtonReleasedEvent(EMouse::Left), pointAt(20.0f, 10.0f));
    button->setEnabled(false);
    EXPECT_EQ(labelInk(tree), kFamilyInk);
}

TEST(ButtonTextStateTest, TurningInkFromStateOnPushesTheCurrentStateImmediately)
{
    auto theme = std::make_shared<UITheme>();
    FButtonStyle buttonStyle;
    buttonStyle.textColor      = kRestInk;
    buttonStyle.hoverTextColor = kHoverInk;
    theme->define<FButtonStyle>("button", buttonStyle);
    FTextStyle textFamily;
    textFamily.textColor = kFamilyInk;
    theme->define<FTextStyle>("text", textFamily);

    WidgetTree tree({.width = 300, .height = 200});
    tree.setTheme(theme.get());
    auto button = makeLabeledButton(tree, "LatePolicy");
    button->setLabelInkFromState(false);
    tree.layout();

    (void)tree.dispatchEvent(MouseMoveEvent(20.0f, 10.0f), pointAt(20.0f, 10.0f));
    EXPECT_EQ(labelInk(tree), kFamilyInk);

    button->setLabelInkFromState(true);
    EXPECT_EQ(labelInk(tree), kHoverInk);

    button->setLabelInkFromState(false);
    EXPECT_EQ(labelInk(tree), kFamilyInk);
}

} // namespace ya
