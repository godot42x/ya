// Dock notification + policy-hook lifetime contract (windowless).
//
// Two rules the dock context follows, both the same shape as the widget
// handler rule (`GuiHandlerLifetimeTest`) and as `MulticastDelegate::broadcast`:
//
//   1. A notification runs the listener list as it was at ENTRY. A listener
//      appended by another listener runs on the NEXT notification, never the
//      one in flight; the loop never walks the live vector, so appending from
//      inside cannot invalidate the iteration. The snapshot owns a copy of each
//      closure, so a listener already in this round still runs even if the
//      caller drops it mid-flight (this list has no removal API today).
//   2. Host policy hooks (`canAdoptPanel` / `canAdoptOntoLeaf` /
//      `chooseAdoptLeaf` / `realizeNoTargetTearOff` / `onTabBarDoubleClick`) are
//      re-armed at runtime, so the call site copies the hook before calling it:
//      a hook that replaces itself from inside must not free its own closure.

#include "GUI/Widgets/Controls/DockSpace/DockContext.h"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace ya
{
namespace
{

/// Capture heavy enough that freeing a closure while its own body still runs
/// shows up as a live-count drop instead of luck (same probe as
/// GuiHandlerLifetimeTest).
struct FLifetimeTag
{
    explicit FLifetimeTag(int* live) : _live(live) { ++*_live; }
    FLifetimeTag(const FLifetimeTag& other) : _live(other._live) { ++*_live; }
    FLifetimeTag& operator=(const FLifetimeTag&) = delete;
    ~FLifetimeTag() { --*_live; }

    int*                        _live = nullptr;
    std::array<std::byte, 2048> padding{};
};

} // namespace

TEST(DockListenerContractTest, ListenerAppendedDuringNotificationRunsNextTimeOnly)
{
    FDockContext context;

    int  firstCalls = 0;
    int  lateCalls  = 0;
    bool bAppended  = false;

    context.appendOnDockUpdated([&]
    {
        ++firstCalls;
        if (bAppended) {
            return;
        }
        bAppended = true;
        // Appending from inside the notification used to reallocate the vector
        // under the live range-for. Several pushes make the reallocation certain
        // instead of incidental; the snapshot must absorb all of them.
        for (int i = 0; i < 4; ++i) {
            context.appendOnDockUpdated([&lateCalls] { ++lateCalls; });
        }
    });

    context.fireDockUpdated();
    EXPECT_EQ(firstCalls, 1);
    EXPECT_EQ(lateCalls, 0) << "a listener appended mid-notification runs on the NEXT notification";

    context.fireDockUpdated();
    EXPECT_EQ(firstCalls, 2);
    EXPECT_EQ(lateCalls, 4) << "all four appended listeners belong to the second round";

    context.fireDockUpdated();
    EXPECT_EQ(firstCalls, 3);
    EXPECT_EQ(lateCalls, 8);
}

TEST(DockListenerContractTest, ListenerMayHollowTheSingleSlotAndAppendMidNotification)
{
    FDockContext context;

    int  singleCalls = 0;
    int  firstCalls  = 0;
    int  secondCalls = 0;
    int  lateCalls   = 0;
    int  liveTags    = 0;
    int  liveInBody  = -1;
    bool bAppended   = false;

    context.setOnFloatingUpdated([&] { ++singleCalls; });
    context.appendOnFloatingUpdated([&, tag = FLifetimeTag(&liveTags)]
    {
        ++firstCalls;
        // Hollow the single slot and append another listener while the list is
        // being walked: neither may disturb the listeners already in this round.
        context.setOnFloatingUpdated(nullptr);
        if (!bAppended) {
            bAppended = true;
            context.appendOnFloatingUpdated([&lateCalls] { ++lateCalls; });
        }
        (void)tag.padding[0];
        liveInBody = liveTags;
    });
    context.appendOnFloatingUpdated([&secondCalls] { ++secondCalls; });

    context.fireFloatingUpdated();
    EXPECT_EQ(singleCalls, 1) << "the single callback is copied at entry, before listeners run";
    EXPECT_EQ(firstCalls, 1);
    EXPECT_EQ(secondCalls, 1) << "a listener later in the entry snapshot still runs";
    EXPECT_EQ(lateCalls, 0);
    EXPECT_GE(liveInBody, 1) << "the entry snapshot must keep this listener alive across its own append";

    // Second round: the hollow single slot stays silent, the appended listener
    // joins (it is part of the list as of this entry).
    context.fireFloatingUpdated();
    EXPECT_EQ(singleCalls, 1);
    EXPECT_EQ(firstCalls, 2);
    EXPECT_EQ(secondCalls, 2);
    EXPECT_EQ(lateCalls, 1);
    EXPECT_EQ(liveTags, 1) << "one live copy left: the listener still armed on the list";
}

TEST(DockListenerContractTest, PolicyHookMayReplaceItselfWhileItRuns)
{
    FDockContext context;

    int liveTags   = 0;
    int liveInBody = -1;
    int oldCalls   = 0;
    int newCalls   = 0;

    FDockContext* const contextRaw = &context;
    context.canAdoptPanel          = [&, tag = FLifetimeTag(&liveTags)](std::string_view, uint32_t, std::string_view)
    {
        ++oldCalls;
        // A workspace / placement switch re-arms the import filter; doing it from
        // inside the hook must not free the closure that is executing.
        contextRaw->canAdoptPanel = [&](std::string_view, uint32_t, std::string_view)
        {
            ++newCalls;
            return false;
        };
        (void)tag.padding[0];
        liveInBody = liveTags;
        return true;
    };

    EXPECT_TRUE(context.acceptsImportedPanel("panel", 0, "doc"));
    EXPECT_EQ(oldCalls, 1);
    EXPECT_GE(liveInBody, 1) << "the executing hook was destroyed by its own rewire";

    // The replacement owns the filter from here on, and the old closure is gone.
    EXPECT_FALSE(context.acceptsImportedPanel("panel", 0, "doc"));
    EXPECT_EQ(oldCalls, 1);
    EXPECT_EQ(newCalls, 1);
    EXPECT_EQ(liveTags, 0);

    // Same snapshot rule for the leaf picker (another hook on the same session).
    int chooseCalls = 0;
    context.chooseAdoptLeaf = [&](std::string_view, uint32_t, std::string_view) -> DockNodeId
    {
        ++chooseCalls;
        context.chooseAdoptLeaf = nullptr;
        return 7u;
    };
    EXPECT_EQ(context.adoptLeafFor("panel", 0, "doc"), 7u);
    EXPECT_EQ(context.adoptLeafFor("panel", 0, "doc"), kInvalidDockNodeId)
        << "the cleared picker falls back to the default leaf";
    EXPECT_EQ(chooseCalls, 1);
}

} // namespace ya
