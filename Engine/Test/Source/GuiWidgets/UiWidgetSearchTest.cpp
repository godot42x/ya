/// ui.find's engine half: "where is the widget labelled X, what does it say, and
/// would it take a click?". Editor automation clicks what this returns, so a
/// missed match or a false "enabled" is a click that lands somewhere harmless --
/// and therefore a silent failure.

#include "GUI/Widgets/Controls/ComboBox.h"
#include "GUI/Widgets/Controls/Panel.h"
#include "GUI/Widgets/Controls/TabBar.h"
#include "GUI/Widgets/Controls/Text.h"
#include "GUI/Widgets/UIElement.h"
#include "GUI/Widgets/UiWidgetSearch.h"

#include <gtest/gtest.h>

#include <memory>
#include <string>

namespace ya
{
namespace
{

UIElementRef addChild(const UIElementRef& parent, UIElementRef child)
{
    parent->addDetachedChild(child);
    return child;
}

/// The shape the editor's settings panel has: a tab strip, a row label and a
/// combo inside a container.
struct Fixture
{
    UIElementRef root     = std::make_shared<UICanvasPanel>("root");
    UIElementRef settings = addChild(root, std::make_shared<UICanvasPanel>("settings"));
    UIElementRef tabs     = addChild(settings, std::make_shared<UITabBar>("tabs"));
    UIElementRef rowLabel = addChild(settings, std::make_shared<UIText>("aaLabel"));
    UIElementRef combo    = addChild(settings, std::make_shared<UIComboBox>("aaCombo"));

    Fixture()
    {
        if (auto* bar = dynamic_cast<UITabBar*>(tabs.get())) {
            bar->addTab("Stats");
            bar->addTab("Render");
        }
        static_cast<UIText*>(rowLabel.get())->setText("Anti-aliasing");
        auto* box   = static_cast<UIComboBox*>(combo.get());
        box->_items = {"Off", "FXAA", "TAA"};
        box->setSelectedIndex(0);
    }
};

TEST(UiWidgetSearchTest, FindsByTextSubstringAndReportsTheWidgetItFound)
{
    Fixture    fixture;
    const auto matches = findWidgets(*fixture.root, UiWidgetQuery{.text = "anti-ali"});
    ASSERT_EQ(matches.size(), 1u);
    EXPECT_EQ(matches[0].name, "aaLabel");
    EXPECT_EQ(matches[0].type, "text");
    EXPECT_EQ(matches[0].text, "Anti-aliasing");
    EXPECT_TRUE(matches[0].enabled);
    // The rect is the widget's laid-out rect, so a caller clicks exactly what the
    // tree believes it laid out.
    const Rect2D& laidOut = fixture.rowLabel->getLayoutRect();
    EXPECT_FLOAT_EQ(matches[0].x, laidOut.pos.x);
    EXPECT_FLOAT_EQ(matches[0].width, laidOut.extent.x);
}

TEST(UiWidgetSearchTest, FindsComboByIDAndReportsItsCurrentValue)
{
    Fixture    fixture;
    const auto matches = findWidgets(*fixture.root, UiWidgetQuery{.id = "aaCombo"});
    ASSERT_EQ(matches.size(), 1u);
    EXPECT_EQ(matches[0].type, "combo");
    // How a caller learns the current choice without a screenshot.
    EXPECT_EQ(matches[0].value, "Off");

    static_cast<UIComboBox*>(fixture.combo.get())->setSelectedIndex(2);
    EXPECT_EQ(findWidgets(*fixture.root, UiWidgetQuery{.id = "aaCombo"}).at(0).value, "TAA");
}

TEST(UiWidgetSearchTest, TabLabelsAreFindableSoAPanelOpensByItsTitle)
{
    Fixture    fixture;
    const auto matches = findWidgets(*fixture.root, UiWidgetQuery{.text = "Render"});
    ASSERT_EQ(matches.size(), 1u);
    EXPECT_EQ(matches[0].type, "tab");
    EXPECT_EQ(matches[0].text, "Render");
}

TEST(UiWidgetSearchTest, DisabledAncestorIsReportedNotEnabled)
{
    Fixture fixture;
    fixture.settings->setEnabled(false);
    // Found, so the caller knows it exists; not enabled, so it knows the click
    // would do nothing.
    const auto matches = findWidgets(*fixture.root, UiWidgetQuery{.id = "aaLabel"});
    ASSERT_EQ(matches.size(), 1u);
    EXPECT_FALSE(matches[0].enabled);
}

TEST(UiWidgetSearchTest, AnEmptyQueryMatchesNothingAndLimitCapsTheRest)
{
    Fixture fixture;
    // Both terms empty is not "everything": a dump is not a query.
    EXPECT_TRUE(findWidgets(*fixture.root, UiWidgetQuery{}).empty());

    if (auto* bar = dynamic_cast<UITabBar*>(fixture.tabs.get())) {
        for (int index = 0; index < 5; ++index) {
            bar->addTab(std::string("Tab") + std::to_string(index));
        }
    }
    EXPECT_EQ(findWidgets(*fixture.root, UiWidgetQuery{.text = "Tab", .limit = 3}).size(), 3u);
}

} // namespace
} // namespace ya
