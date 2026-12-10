// Secure text field: the buffer keeps the real value, the screen shows masks.
//
// A settings page that paints an API key in plain text leaks it to every
// screenshot, and a field that "forgets" the model would save the mask over the
// secret. These cases pin both halves: presentation reads a projection (mask,
// measure, hit test), semantics stay on the real buffer (caret, selection,
// edits, commit payload, clipboard refusal).

#include "GUI/Layout/UICanvasLayout.h"
#include "GUI/Widgets/Controls/TextField.h"
#include "GUI/Widgets/TextRaster.h"
#include "GUI/Widgets/UIFrameSnapshot.h"
#include "GUI/Widgets/WidgetTree.h"
#include "Render/Resources/FontManager.h"

#include "Core/Event.h"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace ya
{
namespace
{

constexpr uint32_t kSecureProbeFontSize = 37;
constexpr float    kAsciiAdvance        = 8.0f;
constexpr float    kMaskAdvance         = 12.0f;

void registerSecureProbeFont()
{
    auto font        = std::make_shared<Font>();
    font->fontSize   = static_cast<float>(kSecureProbeFontSize);
    font->lineHeight = 20.0f;
    font->ascent     = 16.0f;
    auto glyph       = [&font](uint32_t codePoint, float advance)
    {
        Character ch;
        ch.size       = {static_cast<int>(advance), static_cast<int>(font->fontSize)};
        ch.bearing    = {0, 0};
        ch.advance    = {advance, 0.0f};
        ch.designSize = kSecureProbeFontSize;
        font->characters[codePoint] = ch;
    };
    for (uint32_t cp = 32; cp < 127; ++cp) {
        glyph(cp, kAsciiAdvance);
    }
    glyph(0x2022u, kMaskAdvance);   // U+2022 BULLET, the mask glyph
    FontManager::get()->registerFont(DEFAULT_RUNTIME_FONT_NAME, kSecureProbeFontSize, font);
}

WidgetEventContext pointAt(float x, float y)
{
    WidgetEventContext ctx;
    ctx.logicalPoint = {x, y};
    return ctx;
}

KeyPressedEvent makeKeyPress(EKey::T key, uint32_t mod = 0)
{
    KeyPressedEvent event;
    event._keyCode = key;
    event._mod     = mod;
    return event;
}

uint32_t primaryMod()
{
#if defined(__APPLE__)
    return EKeyMod::LMeta;
#else
    return EKeyMod::LCtrl;
#endif
}

std::shared_ptr<UITextField> attachField(WidgetTree& tree, const std::string& name, const std::string& text,
                                        bool secure)
{
    auto field = std::make_shared<UITextField>(name);
    field->setFontSize(kSecureProbeFontSize);
    field->setText(text);
    field->setSecureDisplay(secure);
    FCanvasSlotArgs slot;
    slot.fixedSize = {260.0f, 30.0f};
    (void)tree.attachToLayer(WidgetTree::ELayer::Content, field, slot);
    tree.layout();
    return field;
}

const UIFrameDrawItem* findTextItem(const UIFrameSnapshot& snapshot)
{
    for (const UIFrameDrawItem& item : snapshot.items) {
        if (item.kind == UIFrameDrawItem::EKind::Text) {
            return &item;
        }
    }
    return nullptr;
}

} // namespace

TEST(SecureTextFieldTest, SecureFieldPaintsOneMaskGlyphPerCodePoint)
{
    registerSecureProbeFont();
    WidgetTree tree({.width = 300, .height = 60});
    auto       field = attachField(tree, "Secret", "sk-abc", true);

    const UIFrameSnapshot  snapshot = tree.buildSnapshot(UIFrameBuildContext{});
    const UIFrameDrawItem* item     = findTextItem(snapshot);
    ASSERT_NE(item, nullptr);
    EXPECT_EQ(item->text, "••••••");
    EXPECT_EQ(field->getText(), "sk-abc");
    EXPECT_EQ(field->displayText(), "••••••");

    field->setText("密钥");
    const UIFrameSnapshot  cjk     = tree.buildSnapshot(UIFrameBuildContext{});
    const UIFrameDrawItem* cjkItem = findTextItem(cjk);
    ASSERT_NE(cjkItem, nullptr);
    EXPECT_EQ(cjkItem->text, "••");
    EXPECT_EQ(field->getText(), "密钥");
}

TEST(SecureTextFieldTest, PlainFieldStillPaintsTheRealValue)
{
    registerSecureProbeFont();
    WidgetTree tree({.width = 300, .height = 60});
    auto       field = attachField(tree, "Plain", "sk-abc", false);

    const UIFrameSnapshot  snapshot = tree.buildSnapshot(UIFrameBuildContext{});
    const UIFrameDrawItem* item     = findTextItem(snapshot);
    ASSERT_NE(item, nullptr);
    EXPECT_EQ(item->text, "sk-abc");
    EXPECT_EQ(field->displayText(), "sk-abc");
}

TEST(SecureTextFieldTest, SecureFieldMeasuresTheMask)
{
    registerSecureProbeFont();
    WidgetTree tree({.width = 300, .height = 120});
    auto       plain  = attachField(tree, "Plain", "aaaaaa", false);
    auto       secure = attachField(tree, "Secret", "aaaaaa", true);

    EXPECT_FLOAT_EQ(secure->computeDesiredSize().x - plain->computeDesiredSize().x, 24.0f);
}

TEST(SecureTextFieldTest, FirstKeystrokeReplacesTheWholeValue)
{
    registerSecureProbeFont();
    WidgetTree tree({.width = 300, .height = 60});
    auto       field = attachField(tree, "Secret", "sk-abc", true);

    tree.setFocus(field.get());
    EXPECT_TRUE(field->hasSelection());
    EXPECT_EQ(field->getSelectionAnchor(), 0u);
    EXPECT_EQ(field->getCursorIndex(), 6u);

    EXPECT_EQ(tree.dispatchEvent(KeyTypedEvent("x"), pointAt(0.0f, 0.0f)),
              EWidgetRouteResult::HandledExclusive);
    EXPECT_EQ(field->getText(), "x");
    EXPECT_EQ(field->displayText(), "•");
}

TEST(SecureTextFieldTest, KeystrokesAfterTheFirstExtendTheNewValue)
{
    registerSecureProbeFont();
    WidgetTree tree({.width = 300, .height = 60});
    auto       field = attachField(tree, "Secret", "sk-abc", true);
    tree.setFocus(field.get());

    for (const char* typed : {"n", "e", "w"}) {
        (void)tree.dispatchEvent(KeyTypedEvent(typed), pointAt(0.0f, 0.0f));
    }
    EXPECT_EQ(field->getText(), "new") << "only the first keystroke replaces the stored value";
    EXPECT_EQ(field->displayText(), "•••");

    (void)tree.dispatchEvent(makeKeyPress(EKey::Backspace), pointAt(0.0f, 0.0f));
    EXPECT_EQ(field->getText(), "ne") << "Backspace removes the last character, not the whole value";
}

TEST(SecureTextFieldTest, SecureFieldIgnoresCaretNavigation)
{
    registerSecureProbeFont();
    WidgetTree tree({.width = 300, .height = 60});
    auto       field = attachField(tree, "Secret", "sk-abc", true);
    tree.setFocus(field.get());

    const EKey::T keys[] = {EKey::Left, EKey::Right, EKey::Home, EKey::End};
    for (const EKey::T key : keys) {
        EXPECT_EQ(tree.dispatchEvent(makeKeyPress(key), pointAt(0.0f, 0.0f)),
                  EWidgetRouteResult::HandledExclusive);
        EXPECT_TRUE(field->hasSelection());
        EXPECT_EQ(field->getCursorIndex(), 6u);
    }
}

TEST(SecureTextFieldTest, SecureFieldRefusesCopyAndCut)
{
    registerSecureProbeFont();
    WidgetTree tree({.width = 300, .height = 60});
    auto       field = attachField(tree, "Secret", "sk-abc", true);
    tree.setClipboardText("sentinel");
    tree.setFocus(field.get());

    EXPECT_EQ(tree.dispatchEvent(makeKeyPress(EKey::K_C, primaryMod()), pointAt(0.0f, 0.0f)),
              EWidgetRouteResult::HandledExclusive);
    EXPECT_EQ(tree.getClipboardText(), "sentinel");

    EXPECT_EQ(tree.dispatchEvent(makeKeyPress(EKey::K_X, primaryMod()), pointAt(0.0f, 0.0f)),
              EWidgetRouteResult::HandledExclusive);
    EXPECT_EQ(tree.getClipboardText(), "sentinel");
    EXPECT_EQ(field->getText(), "sk-abc");
}

TEST(SecureTextFieldTest, SecureFieldPasteReplacesTheValue)
{
    registerSecureProbeFont();
    WidgetTree tree({.width = 300, .height = 60});
    auto       field = attachField(tree, "Secret", "sk-abc", true);
    tree.setClipboardText("fresh-key");
    tree.setFocus(field.get());

    EXPECT_EQ(tree.dispatchEvent(makeKeyPress(EKey::K_V, primaryMod()), pointAt(0.0f, 0.0f)),
              EWidgetRouteResult::HandledExclusive);
    EXPECT_EQ(field->getText(), "fresh-key");
    EXPECT_EQ(field->displayText(), "•••••••••");
}

TEST(SecureTextFieldTest, ClickKeepsTheWholeValueSelected)
{
    registerSecureProbeFont();
    WidgetTree tree({.width = 300, .height = 60});
    auto       field = attachField(tree, "Secret", "sk-abc", true);

    EXPECT_EQ(tree.dispatchEvent(MouseButtonPressedEvent(EMouse::Left), pointAt(120.0f, 15.0f)),
              EWidgetRouteResult::HandledExclusive);
    EXPECT_EQ(tree.getFocused(), field.get());
    EXPECT_TRUE(field->hasSelection());
    EXPECT_EQ(field->getSelectionAnchor(), 0u);
    EXPECT_EQ(field->getCursorIndex(), 6u);
}

TEST(SecureTextFieldTest, DiagnosticsReportTheMask)
{
    registerSecureProbeFont();
    WidgetTree tree({.width = 300, .height = 60});
    auto       field = attachField(tree, "Secret", "sk-abc", true);

    nlohmann::json node;
    field->appendRuntimeDiagnostics(node, tree);
    const std::string reported = node["control"]["text"].get<std::string>();
    EXPECT_EQ(reported, field->displayText());
    EXPECT_EQ(reported.find("sk-abc"), std::string::npos);
}

} // namespace ya
