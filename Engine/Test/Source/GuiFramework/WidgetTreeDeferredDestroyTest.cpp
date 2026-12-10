// Dispatch-safe destruction (windowless, deterministic - it never relies on a
// UAF crash to fail).
//
// Contract: destroying a widget while a dispatch is in flight unlinks it NOW
// but releases the object only after the outermost dispatchEvent returns.
//
//   - a handler that destroys the widget it is called through keeps a live
//     object for the rest of its own body (and for the rest of the route),
//   - structure stays immediately observable: the widget is already detached,
//     so a closed popup can be reopened inside the same callback,
//   - the queue is per-tree, drains in FIFO order at the safe point, and a
//     nested dispatch does not flush it early.

#include "Core/Event.h"

#include "GUI/Widgets/Controls/Button.h"
#include "GUI/Widgets/Controls/Container.h"
#include "GUI/Widgets/WidgetTree.h"

#include <gtest/gtest.h>

#include <string>
#include <vector>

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

/// Witness for a lifetime question: it records its own destruction, so a test
/// asserts on the log instead of on memory it can no longer read.
class FDestroyProbe final : public UIElement
{
  public:
    explicit FDestroyProbe(std::string name, std::vector<std::string>& log)
        : UIElement(std::move(name))
        , _log(&log)
    {
    }

    ~FDestroyProbe() override { _log->push_back(_name); }

  private:
    std::vector<std::string>* _log = nullptr;
};

void click(WidgetTree& tree, float x, float y)
{
    (void)tree.dispatchEvent(MouseButtonPressedEvent(EMouse::Left), pointAt(x, y));
    (void)tree.dispatchEvent(MouseButtonReleasedEvent(EMouse::Left), pointAt(x, y));
}

} // namespace

TEST(WidgetTreeDeferredDestroyTest, HandlerDestroysItsOwnWidgetAndSurvivesItsOwnFrame)
{
    WidgetTree tree({.width = 320, .height = 200});
    auto       button = std::make_shared<UIButton>("SelfDestruct");
    (void)tree.attachToLayer(WidgetTree::ELayer::Content, button, slotAt(10.0f, 10.0f, 120.0f, 24.0f));
    tree.layout();

    UIButton* const         raw  = button.get();
    std::weak_ptr<UIButton> weak = button;

    bool   bAliveInsideHandler  = false;
    bool   bNameReadable        = false;
    bool   bReachedEndOfHandler = false;
    size_t pendingInsideHandler = 0;

    button->onClicked.addLambda([&, raw]()
    {
        // The handler destroys the widget it is being called through, then drops
        // the only other strong reference the test can reach.
        tree.destroy(*raw);
        button.reset();

        bAliveInsideHandler  = !weak.expired();
        bNameReadable        = raw->_name == "SelfDestruct";
        pendingInsideHandler = tree.getDeferredDestructionCount();
        bReachedEndOfHandler = true;
    });

    click(tree, 40.0f, 20.0f);

    EXPECT_TRUE(bReachedEndOfHandler);
    EXPECT_TRUE(bAliveInsideHandler) << "a widget destroyed by its own handler must outlive the handler";
    EXPECT_TRUE(bNameReadable);
    EXPECT_GE(pendingInsideHandler, 1u) << "the destruction is booked, not performed";

    EXPECT_TRUE(weak.expired());
    EXPECT_EQ(tree.getDeferredDestructionCount(), 0u);
}

TEST(WidgetTreeDeferredDestroyTest, ElementLevelRemovalInsideAHandlerIsParkedUntilTheSafePoint)
{
    WidgetTree tree({.width = 320, .height = 200});
    std::vector<std::string> destroyed;

    auto host   = std::make_shared<UIContainer>("Host");
    auto first  = std::make_shared<FDestroyProbe>("First", destroyed);
    auto second = std::make_shared<FDestroyProbe>("Second", destroyed);
    (void)host->addChild(first);
    (void)host->addChild(second);
    auto button = std::make_shared<UIButton>("Killer");
    (void)tree.attachToLayer(WidgetTree::ELayer::Content, host, slotAt(10.0f, 10.0f, 200.0f, 120.0f));
    (void)tree.attachToLayer(WidgetTree::ELayer::Content, button, slotAt(10.0f, 150.0f, 120.0f, 24.0f));
    tree.layout();

    std::weak_ptr<FDestroyProbe> weakFirst  = first;
    std::weak_ptr<FDestroyProbe> weakSecond = second;
    std::vector<std::string>     destroyedInsideHandler;
    bool                         bBothAliveInside = false;

    button->onClicked.addLambda([&]()
    {
        // Element-level removal reaches the tree through the released child
        // edge; the parent's dropped reference is adopted instead of released.
        tree.detach(*first);
        first.reset();
        tree.detach(*second);
        second.reset();

        destroyedInsideHandler = destroyed;
        bBothAliveInside       = !weakFirst.expired() && !weakSecond.expired();
    });

    click(tree, 40.0f, 160.0f);

    EXPECT_TRUE(bBothAliveInside);
    EXPECT_TRUE(destroyedInsideHandler.empty()) << "nothing may die while the route is still delivering";

    EXPECT_TRUE(weakFirst.expired());
    EXPECT_TRUE(weakSecond.expired());
    ASSERT_EQ(destroyed.size(), 2u);
    EXPECT_EQ(destroyed[0], "First") << "the safe point drains in FIFO order";
    EXPECT_EQ(destroyed[1], "Second");
    EXPECT_EQ(tree.getDeferredDestructionCount(), 0u);
}

TEST(WidgetTreeDeferredDestroyTest, DetachAllChildrenInsideAHandlerParksTheReleasedSubtrees)
{
    WidgetTree tree({.width = 320, .height = 200});
    std::vector<std::string> destroyed;

    auto host   = std::make_shared<UIContainer>("Host");
    auto first  = std::make_shared<FDestroyProbe>("First", destroyed);
    auto second = std::make_shared<FDestroyProbe>("Second", destroyed);
    (void)host->addChild(first);
    (void)host->addChild(second);
    auto button = std::make_shared<UIButton>("Killer");
    (void)tree.attachToLayer(WidgetTree::ELayer::Content, host, slotAt(10.0f, 10.0f, 200.0f, 120.0f));
    (void)tree.attachToLayer(WidgetTree::ELayer::Content, button, slotAt(10.0f, 150.0f, 120.0f, 24.0f));
    tree.layout();

    std::weak_ptr<FDestroyProbe> weakFirst  = first;
    std::weak_ptr<FDestroyProbe> weakSecond = second;
    bool                         bBothAliveInside = false;
    bool                         bHostEmptyInside = false;
    size_t                       pendingInside   = 0;
    std::vector<std::string>     destroyedInsideHandler;

    button->onClicked.addLambda([&]()
    {
        host->detachAllChildren();
        pendingInside = tree.getDeferredDestructionCount();
        first.reset();
        second.reset();
        destroyedInsideHandler = destroyed;
        bHostEmptyInside = host->getChildren().empty();
        bBothAliveInside = !weakFirst.expired() && !weakSecond.expired();
    });

    click(tree, 40.0f, 160.0f);

    EXPECT_TRUE(bHostEmptyInside);
    EXPECT_TRUE(bBothAliveInside) << "the released subtrees must outlive the handler";
    EXPECT_GT(pendingInside, 0u) << "detachAllChildren must reach the tree safe point";
    EXPECT_TRUE(destroyedInsideHandler.empty()) << "nothing may die while the route is still delivering";
    EXPECT_TRUE(weakFirst.expired());
    EXPECT_TRUE(weakSecond.expired());
    ASSERT_EQ(destroyed.size(), 2u);
    EXPECT_EQ(destroyed[0], "First");
    EXPECT_EQ(destroyed[1], "Second");
    EXPECT_EQ(tree.getDeferredDestructionCount(), 0u);
}

TEST(WidgetTreeDeferredDestroyTest, DestroyOutsideDispatchReleasesImmediately)
{
    WidgetTree tree({.width = 320, .height = 200});
    std::vector<std::string> destroyed;

    auto victim = std::make_shared<FDestroyProbe>("Victim", destroyed);
    (void)tree.attachToLayer(WidgetTree::ELayer::Content, victim, slotAt(10.0f, 10.0f, 80.0f, 24.0f));
    tree.layout();

    ASSERT_FALSE(tree.isDispatchingEvent());
    tree.destroy(*victim);
    victim.reset();

    EXPECT_EQ(destroyed.size(), 1u) << "no dispatch, no queue: the release is the safe point";
    EXPECT_EQ(tree.getDeferredDestructionCount(), 0u);
}

TEST(WidgetTreeDeferredDestroyTest, HandlerCanReattachBeforeTheSafePoint)
{
    WidgetTree tree({.width = 320, .height = 200});
    auto       button = std::make_shared<UIButton>("Reopen");
    (void)tree.attachToLayer(WidgetTree::ELayer::Content, button, slotAt(10.0f, 10.0f, 120.0f, 24.0f));
    tree.layout();

    std::weak_ptr<UIButton> weak = button;
    bool                    bReattachedInsideHandler = false;
    bool                    bAliveInsideHandler      = false;

    button->onClicked.addLambda([&]()
    {
        tree.destroy(*button);
        button.reset();

        // Structure is immediate even though the object is parked: a popup
        // closed and reopened in the same handler must see the new structure.
        auto revived = weak.lock();
        ASSERT_TRUE(revived);
        (void)tree.attachToLayer(WidgetTree::ELayer::Content, revived, slotAt(20.0f, 20.0f, 120.0f, 24.0f));
        bReattachedInsideHandler = revived->isAttached();
        bAliveInsideHandler      = !weak.expired();
    });

    click(tree, 40.0f, 20.0f);

    EXPECT_TRUE(bReattachedInsideHandler);
    EXPECT_TRUE(bAliveInsideHandler);
    EXPECT_FALSE(weak.expired()) << "the reattached widget owns an edge and must outlive the safe point";
    EXPECT_EQ(tree.getDeferredDestructionCount(), 0u);
}

TEST(WidgetTreeDeferredDestroyTest, NestedDispatchDoesNotFlushTheQueueEarly)
{
    WidgetTree tree({.width = 320, .height = 200});
    auto       button = std::make_shared<UIButton>("SelfDestruct");
    (void)tree.attachToLayer(WidgetTree::ELayer::Content, button, slotAt(10.0f, 10.0f, 120.0f, 24.0f));
    tree.layout();

    UIButton* const         raw  = button.get();
    std::weak_ptr<UIButton> weak = button;

    EWidgetRouteResult nestedResult       = EWidgetRouteResult::HandledExclusive;
    bool               bDispatchingInside = false;
    size_t             pendingAfterNested = 0;
    bool               bAliveInside       = false;

    button->onClicked.addLambda([&, raw]()
    {
        tree.destroy(*raw);
        button.reset();
        bAliveInside = !weak.expired();

        // A pending destruction does not make a nested route legal: the queue
        // answers a lifetime question, not a re-entrancy one.
        nestedResult       = tree.dispatchEvent(MouseButtonPressedEvent(EMouse::Left), pointAt(1.0f, 1.0f));
        bDispatchingInside = tree.isDispatchingEvent();
        pendingAfterNested = tree.getDeferredDestructionCount();
    });

    click(tree, 40.0f, 20.0f);

    EXPECT_EQ(nestedResult, EWidgetRouteResult::NotHandled);
    EXPECT_TRUE(bDispatchingInside) << "the refused dispatch must not disturb the outer depth";
    EXPECT_TRUE(bAliveInside);
    EXPECT_GE(pendingAfterNested, 1u) << "the refused dispatch must not flush the queue early";

    EXPECT_TRUE(weak.expired());
    EXPECT_EQ(tree.getDeferredDestructionCount(), 0u);
}

} // namespace ya
