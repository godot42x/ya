// SelectableRow invokes two slots from one release gesture. Both slots and the
// item id are one snapshot: activation may rewire its sibling while it runs.

#include "Core/Event.h"

#include "GUI/Widgets/Controls/SelectableRow.h"

#include <gtest/gtest.h>

#include <memory>
#include <string>

namespace ya
{
namespace
{

WidgetEventContext captureAt(float x, float y)
{
    WidgetEventContext ctx;
    ctx.logicalPoint = {x, y};
    ctx.bViaCapture  = true;
    return ctx;
}

} // namespace

TEST(SelectableRowSnapshotTest, ActivationCannotDropTheDoubleClickFromTheSameRelease)
{
    auto row      = std::make_shared<UISelectableRow>("Row");
    row->_itemId  = "row-a";

    int activates    = 0;
    int doubleClicks = 0;
    UISelectableRow* const rowRaw = row.get();
    row->_onActivate = [&](const std::string&)
    {
        ++activates;
        // A presenter commonly rebuilds this row from its activation callback.
        rowRaw->_onDoubleClick = nullptr;
    };
    row->_onDoubleClick = [&](const std::string&) { ++doubleClicks; };

    MouseButtonPressedEvent press(EMouse::Left);
    press._clickCount = 2;
    ASSERT_TRUE(row->handleInputEvent(press, captureAt(10.0f, 10.0f)));
    ASSERT_TRUE(row->handleInputEvent(MouseButtonReleasedEvent(EMouse::Left), captureAt(10.0f, 10.0f)));

    EXPECT_EQ(activates, 1);
    EXPECT_EQ(doubleClicks, 1) << "the double-click was configured on the press and must reach this release";
}

TEST(SelectableRowSnapshotTest, ActivateHandlerSurvivesItsOwnRewire)
{
    auto row      = std::make_shared<UISelectableRow>("Row");
    row->_itemId  = "row-a";

    std::weak_ptr<int> weakToken;
    bool bAliveInsideHandler      = false;
    UISelectableRow* const rowRaw = row.get();
    {
        auto token = std::make_shared<int>(0);
        weakToken  = token;
        row->_onActivate = [token, weakToken, rowRaw, &bAliveInsideHandler](const std::string&)
        {
            rowRaw->_onActivate = nullptr;
            bAliveInsideHandler = !weakToken.expired();
        };
    }

    MouseButtonPressedEvent press(EMouse::Left);
    ASSERT_TRUE(row->handleInputEvent(press, captureAt(10.0f, 10.0f)));
    ASSERT_TRUE(row->handleInputEvent(MouseButtonReleasedEvent(EMouse::Left), captureAt(10.0f, 10.0f)));

    EXPECT_TRUE(bAliveInsideHandler) << "the call-site copy must keep the running closure alive";
    EXPECT_TRUE(weakToken.expired()) << "the rewired closure is gone after the call";
}

} // namespace ya
