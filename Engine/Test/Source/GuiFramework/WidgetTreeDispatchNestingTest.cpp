#include "GUI/Widgets/Controls/Button.h"
#include "GUI/Widgets/WidgetTree.h"

#include <gtest/gtest.h>

#include <memory>
#include <string>

namespace ya
{
namespace
{

constexpr uint32_t kWidth  = 800;
constexpr uint32_t kHeight = 600;

FCanvasSlotArgs slotAt(float x, float y)
{
    FCanvasSlotArgs args;
    args.offset    = {x, y};
    args.fixedSize = {60.0f, 24.0f};
    return args;
}

WidgetEventContext ctxAt(float x, float y)
{
    WidgetEventContext ctx;
    ctx.logicalPoint = {x, y};
    return ctx;
}

/// A full pointer click at `point`: move, press, release. A click is a press
/// and a release; a lone press only opens the capture session.
void clickAt(WidgetTree& tree, float x, float y)
{
    (void)tree.dispatchEvent(MouseMoveEvent(x, y), ctxAt(x, y));
    (void)tree.dispatchEvent(MouseButtonPressedEvent(EMouse::Left), ctxAt(x, y));
    (void)tree.dispatchEvent(MouseButtonReleasedEvent(EMouse::Left), ctxAt(x, y));
}

} // namespace

// A nested dispatchEvent -- a handler dispatching again, not via injection -- must
// leave the outermost route trace on the tree: the inner event reports to its own
// caller only. Without the saved/restored scope, getLastRouteTrace() after the
// outer dispatch returns the inner target, and every observer reads a route that
// never happened for the event they dispatched.
TEST(WidgetTreeDispatchNestingTest, NestedDispatchKeepsTheOutermostRouteTrace)
{
    WidgetTree tree({.width = kWidth, .height = kHeight});
    auto       outer = std::make_shared<UIButton>("Outer");
    auto       inner = std::make_shared<UIButton>("Inner");
    (void)tree.attach(*tree.getLayer(WidgetTree::ELayer::Content), outer, slotAt(10.0f, 10.0f));
    (void)tree.attach(*tree.getLayer(WidgetTree::ELayer::Content), inner, slotAt(120.0f, 10.0f));
    tree.layout();

    bool bNestedRan = false;
    outer->onClicked.addLambda(
        [&]()
        {
            bNestedRan = true;
            // The inner dispatch clicks the other button, so its trace target is
            // "Inner". If it leaked past the outer dispatch, the assertion below
            // would see that name instead of "Outer".
            clickAt(tree, 150.0f, 20.0f);
        });

    clickAt(tree, 30.0f, 20.0f);

    ASSERT_TRUE(bNestedRan);
    EXPECT_EQ(tree.getLastRouteTrace().target, std::string("Outer"));
    EXPECT_FALSE(tree.isDispatchingEvent());
}

// The depth counter the injection refusal reads: zero outside a dispatch,
// non-zero inside one, and back to zero after the outermost returns. `ui.click`
// refuses on this same predicate, so a regression here re-opens the injection.
TEST(WidgetTreeDispatchNestingTest, DepthIsNonZeroOnlyInsideADispatch)
{
    WidgetTree tree({.width = kWidth, .height = kHeight});
    auto       button = std::make_shared<UIButton>("Button");
    (void)tree.attach(*tree.getLayer(WidgetTree::ELayer::Content), button, slotAt(10.0f, 10.0f));
    tree.layout();

    EXPECT_FALSE(tree.isDispatchingEvent());

    bool bInside     = false;
    bool bNestedSeen = false;
    button->onClicked.addLambda(
        [&]()
        {
            bInside = tree.isDispatchingEvent();
            // Nested dispatch sees a deeper depth too; it must not reset the count.
            (void)tree.dispatchEvent(MouseMoveEvent(30.0f, 20.0f), ctxAt(30.0f, 20.0f));
            bNestedSeen = tree.isDispatchingEvent();
        });

    clickAt(tree, 30.0f, 20.0f);

    EXPECT_TRUE(bInside);
    EXPECT_TRUE(bNestedSeen);
    EXPECT_FALSE(tree.isDispatchingEvent());
}

} // namespace ya
