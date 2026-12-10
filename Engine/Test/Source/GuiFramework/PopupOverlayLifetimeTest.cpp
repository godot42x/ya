// Popup overlay lifetime regression: close() keeps the overlay alive through
// its own dismissal callback, and a dispatch holds it to the same per-tree
// safe point as WidgetTree::deferDestroy(). There is no process-global retired
// list and no "next open" generation to reason about.

#include "Core/Event.h"

#include "GUI/Widgets/WidgetTree.h"
#include "GUI/Widgets/Controls/Button.h"
#include "GUI/Widgets/Controls/ColorEdit.h"
#include "GUI/Widgets/Controls/PopupOverlay.h"
#include "Render/Resources/FontManager.h"

#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <string_view>

namespace ya
{
namespace
{

WidgetEventContext pointAt(float x, float y)
{
    WidgetEventContext ctx;
    ctx.logicalPoint = {x, y};
    return ctx;
}

FCanvasSlotArgs slotAt(float x, float y, float width, float height)
{
    FCanvasSlotArgs args;
    args.offset    = {x, y};
    args.fixedSize = {width, height};
    return args;
}

glm::vec2 rectCenter(const Rect2D& rect)
{
    return rect.pos + rect.extent * 0.5f;
}

UIElement* findByName(UIElement& root, std::string_view name)
{
    if (root._name == name) {
        return &root;
    }
    for (const UIElementRef& child : root.getChildren()) {
        if (!child) {
            continue;
        }
        if (UIElement* hit = findByName(*child, name)) {
            return hit;
        }
    }
    return nullptr;
}

UIPopupOverlay* findPopupOverlay(WidgetTree& tree, std::string_view name)
{
    UIElement* layer = tree.getLayer(WidgetTree::ELayer::Popup);
    if (!layer) {
        return nullptr;
    }
    for (const UIElementRef& child : layer->getChildren()) {
        if (child && child->_name == name) {
            return static_cast<UIPopupOverlay*>(child.get());
        }
    }
    return nullptr;
}

bool clickAt(WidgetTree& tree, const glm::vec2& point)
{
    const EWidgetRouteResult press =
        tree.dispatchEvent(MouseButtonPressedEvent(EMouse::Left), pointAt(point.x, point.y));
    (void)tree.dispatchEvent(MouseButtonReleasedEvent(EMouse::Left), pointAt(point.x, point.y));
    return press != EWidgetRouteResult::NotHandled;
}

std::shared_ptr<Font> makeSyntheticFont(float fontSize, float advancePerChar)
{
    auto font        = std::make_shared<Font>();
    font->fontSize   = fontSize;
    font->lineHeight = fontSize * 1.25f;
    font->ascent     = fontSize;
    font->descent    = fontSize * 0.25f;
    for (uint32_t cp = 32; cp < 127; ++cp) {
        Character ch;
        ch.uvRect            = {};
        ch.size              = {static_cast<int>(advancePerChar), static_cast<int>(fontSize)};
        ch.bearing           = {0, 0};
        ch.advance           = {advancePerChar, 0.0f};
        ch.bInAtlas          = true;
        font->characters[cp] = ch;
    }
    return font;
}

void registerSyntheticFont(uint32_t fontSize = 12, float advancePerChar = 6.0f)
{
    FontManager::get()->registerFont(
        DEFAULT_RUNTIME_FONT_NAME,
        fontSize,
        makeSyntheticFont(static_cast<float>(fontSize), advancePerChar));
}

} // namespace

TEST(PopupOverlayLifetimeTest, DismissMayOpenTheNextOverlay)
{
    WidgetTree tree({.width = 320, .height = 200});

    auto overlayA = std::make_shared<UIPopupOverlay>("OverlayA");
    auto overlayB = std::make_shared<UIPopupOverlay>("OverlayB");

    std::weak_ptr<UIPopupOverlay> weakA           = overlayA;
    bool                          bAliveInDismiss = false;
    UIPopupOverlay* const         rawA            = overlayA.get();

    overlayA->_onDismiss = [&]()
    {
        // The close() call still has a local hold while this callback runs, so
        // the overlay and the widgets owned by its callbacks stay alive.
        overlayB->open(tree);
        bAliveInDismiss = !weakA.expired();
    };

    overlayA->open(tree);
    ASSERT_TRUE(overlayA->isAttached());
    overlayA.reset();
    ASSERT_FALSE(weakA.expired());

    rawA->close();

    EXPECT_TRUE(bAliveInDismiss) << "the overlay was released while its own dismissal callback was still running";
    EXPECT_TRUE(overlayB->isAttached());
    EXPECT_TRUE(weakA.expired()) << "outside a dispatch, the local hold ends when close() returns";
}

TEST(PopupOverlayLifetimeTest, CloseInsideDispatchKeepsOverlayUntilTheOutermostRouteReturns)
{
    WidgetTree tree({.width = 320, .height = 200});

    auto overlay = std::make_shared<UIPopupOverlay>("Overlay");
    auto close   = std::make_shared<UIButton>("Close");
    close->setContentPadding({20.0f, 10.0f});
    overlay->_contentPos    = {10.0f, 10.0f};
    overlay->_contentExtent = {120.0f, 40.0f};
    overlay->addDetachedChild(close);
    overlay->open(tree);
    tree.layout();

    UIPopupOverlay* const         raw  = overlay.get();
    std::weak_ptr<UIPopupOverlay> weak = overlay;
    bool                          bAliveAfterClose = false;
    bool                          bNameReadable    = false;

    close->onClicked.addLambda([&]()
    {
        raw->close();
        // The route is still on the stack. WidgetTree::deferDestroy owns the
        // overlay until the outermost dispatch returns.
        bAliveAfterClose = !weak.expired();
        bNameReadable    = raw->_name == "Overlay";
    });

    ASSERT_TRUE(overlay->isAttached());
    const glm::vec2 point = rectCenter(close->getLayoutRect());
    overlay.reset();
    ASSERT_FALSE(weak.expired()) << "the tree still owns the open overlay";
    clickAt(tree, point);

    EXPECT_TRUE(bAliveAfterClose) << "close() inside a dispatch must not release the overlay under the route";
    EXPECT_TRUE(bNameReadable);
    EXPECT_TRUE(weak.expired()) << "the per-tree safe point releases it after the route returns";
}

TEST(PopupOverlayLifetimeTest, ColorPickerClosesFromItsOwnHandlerAndReopens)
{
    registerSyntheticFont();

    WidgetTree tree({.width = 640, .height = 480});
    auto       colorEdit = std::make_shared<UIColorEdit>("Color");
    (void)tree.attachToLayer(WidgetTree::ELayer::Content, colorEdit, slotAt(20.0f, 20.0f, 280.0f, 22.0f));
    tree.layout();

    UIElement* swatch = findByName(*colorEdit, "Swatch");
    ASSERT_NE(swatch, nullptr);
    const glm::vec2 swatchPoint = rectCenter(swatch->getLayoutRect());

    int                colorChanged = 0;
    bool               bPickerOpenInsideHandler = true;
    UIColorEdit* const colorEditRaw = colorEdit.get();
    colorEdit->_onColorChanged      = [&](const glm::vec4&)
    {
        ++colorChanged;
        colorEditRaw->clearTransientInputState();
        bPickerOpenInsideHandler = colorEditRaw->isPickerOpen();
    };

    ASSERT_TRUE(clickAt(tree, swatchPoint));
    ASSERT_TRUE(colorEdit->isPickerOpen());
    tree.layout();

    UIPopupOverlay* overlay = findPopupOverlay(tree, "ColorPickerOverlay");
    ASSERT_NE(overlay, nullptr);
    const glm::vec2 pickPoint = overlay->_contentPos + glm::vec2{88.0f, 88.0f};

    ASSERT_EQ(tree.dispatchEvent(MouseButtonPressedEvent(EMouse::Left), pointAt(pickPoint.x, pickPoint.y)),
              EWidgetRouteResult::HandledExclusive);
    EXPECT_EQ(colorChanged, 1);
    EXPECT_FALSE(bPickerOpenInsideHandler) << "the handler closed the picker it was called from";
    EXPECT_FALSE(colorEdit->isPickerOpen());

    // The close happened inside the pick dispatch; the tree holds the old
    // overlay to the end of that dispatch, then a fresh picker can open.
    (void)tree.dispatchEvent(MouseButtonReleasedEvent(EMouse::Left), pointAt(pickPoint.x, pickPoint.y));
    tree.layout();
    ASSERT_TRUE(clickAt(tree, swatchPoint));
    ASSERT_TRUE(colorEdit->isPickerOpen());
    tree.layout();

    overlay = findPopupOverlay(tree, "ColorPickerOverlay");
    ASSERT_NE(overlay, nullptr);
    const glm::vec2 newPickPoint = overlay->_contentPos + glm::vec2{80.0f, 100.0f};
    ASSERT_EQ(tree.dispatchEvent(MouseButtonPressedEvent(EMouse::Left), pointAt(newPickPoint.x, newPickPoint.y)),
              EWidgetRouteResult::HandledExclusive);
    EXPECT_EQ(colorChanged, 2) << "the re-opened picker must still report picks";
    EXPECT_FALSE(colorEdit->isPickerOpen());
}

} // namespace ya
