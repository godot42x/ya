// Wrap layout contract: children flow along the line and start a new one when the line is
// full, which is what a tile grid needs and a box cannot express.

#include "GUI/Layout/UILayout.h"
#include "GUI/Widgets/Controls/Border.h"
#include "Render/Resources/FontManager.h"
#include "GUI/Widgets/Controls/Container.h"
#include "GUI/Widgets/Controls/ScrollViewport.h"
#include "GUI/Widgets/Controls/WrapPanel.h"
#include "GUI/Widgets/WidgetTree.h"

#include <gtest/gtest.h>

namespace ya::test
{
namespace
{

std::shared_ptr<UIBorder> attachTile(WidgetTree& tree, UIWrapPanel& wrap, int index, glm::vec2 size)
{
    auto tile = std::make_shared<UIBorder>("Tile" + std::to_string(index));
    wrap.addDetachedChild(tile);
    if (auto* box = wrap.getSlotForChild(*tile) ? wrap.getSlotForChild(*tile)->as<UIBoxSlot>() : nullptr) {
        box->setPreferredSize(size);
    }
    return tile;
}

} // namespace

TEST(WrapLayoutTest, FillsALineThenWrapsToTheNext)
{
    WidgetTree tree({.width = 400, .height = 300});
    auto       wrap = std::make_shared<UIWrapPanel>("Wrap");
    wrap->setSpacing(10.0f);
    wrap->setLineSpacing(4.0f);
    FCanvasSlotArgs args;
    args.fixedSize = {250.0f, 200.0f};
    ASSERT_TRUE(tree.attachToLayer(WidgetTree::ELayer::Content, wrap, args).valid());

    const std::array tiles{attachTile(tree, *wrap, 0, {100.0f, 30.0f}),
                           attachTile(tree, *wrap, 1, {100.0f, 30.0f}),
                           attachTile(tree, *wrap, 2, {100.0f, 30.0f})};
    tree.layout();

    // 100 + 10 + 100 = 210 fits in 250; the third tile cannot, so it starts a new line.
    EXPECT_FLOAT_EQ(tiles[0]->_layoutRect.pos.x, 0.0f);
    EXPECT_FLOAT_EQ(tiles[1]->_layoutRect.pos.x, 110.0f);
    EXPECT_FLOAT_EQ(tiles[2]->_layoutRect.pos.x, 0.0f);
    EXPECT_FLOAT_EQ(tiles[2]->_layoutRect.pos.y, 34.0f);   // one tile plus line spacing
}

TEST(WrapLayoutTest, AChildWiderThanTheLineStillGetsPlaced)
{
    WidgetTree tree({.width = 400, .height = 300});
    auto       wrap = std::make_shared<UIWrapPanel>("Wrap");
    wrap->setLineAlignment(EWidgetAlignH::Center);
    FCanvasSlotArgs args;
    args.fixedSize = {100.0f, 200.0f};
    ASSERT_TRUE(tree.attachToLayer(WidgetTree::ELayer::Content, wrap, args).valid());

    // The first child is wider than the content box. A wrap loop that only breaks on
    // overflow would spin on it, so it has to take the child anyway.
    auto wide = attachTile(tree, *wrap, 0, {180.0f, 20.0f});
    auto next = attachTile(tree, *wrap, 1, {40.0f, 20.0f});
    tree.layout();

    ASSERT_NE(wide, nullptr);
    EXPECT_FLOAT_EQ(wide->_layoutRect.extent.x, 180.0f);
    EXPECT_FLOAT_EQ(wide->_layoutRect.pos.x, 0.0f) << "a line wider than the box is not centred";

    // The following child starts on the next line.
    EXPECT_FLOAT_EQ(next->_layoutRect.pos.y, 20.0f);
    EXPECT_FLOAT_EQ(next->_layoutRect.pos.x, 30.0f) << "centre puts a 40-wide tile in a 100 box";
}

TEST(WrapLayoutTest, HeightForWidthCountsTheWrappedLines)
{
    WidgetTree tree({.width = 400, .height = 600});
    auto       wrap = std::make_shared<UIWrapPanel>("Wrap");
    wrap->setSpacing(10.0f);
    wrap->setLineSpacing(4.0f);
    FCanvasSlotArgs args;
    args.fixedSize = {400.0f, 600.0f};
    ASSERT_TRUE(tree.attachToLayer(WidgetTree::ELayer::Content, wrap, args).valid());

    for (int i = 0; i < 6; ++i) {
        ASSERT_NE(attachTile(tree, *wrap, i, {100.0f, 30.0f}), nullptr);
    }

    // Without a width nothing can wrap, so the plain measure is one line. Sizing a scroll
    // host's content by that is what clipped the rest of the grid away.
    EXPECT_FLOAT_EQ(wrap->computeDesiredSize().y, 30.0f);

    // At 250 wide: 100 + 10 + 100 fits, a third does not, so six tiles make three lines;
    // 3 * 30 plus 2 * 4 line spacing.
    EXPECT_FLOAT_EQ(wrap->computeDesiredSizeForWidth(250.0f).y, 98.0f);

    // Two columns pack the same six into three lines of two.
    wrap->setColumns(2);
    EXPECT_FLOAT_EQ(wrap->computeDesiredSizeForWidth(250.0f).y, 98.0f);
}

TEST(WrapLayoutTest, AWrappedGridNestedUnderAScrollReportsItsFullHeight)
{
    // scroll -> column -> wrap: the chain the debug panel builds. If the width does not
    // travel down with it, the scroll sizes its content as one line and everything below
    // the fold is clipped -- the panel just looks like it has fewer items.
    WidgetTree tree({.width = 300, .height = 120});
    auto       scroll = std::make_shared<UIScrollViewport>("Scroll");
    FCanvasSlotArgs scrollArgs;
    scrollArgs.fixedSize = {300.0f, 120.0f};
    ASSERT_TRUE(tree.attachToLayer(WidgetTree::ELayer::Content, scroll, scrollArgs).valid());

    auto column = std::make_shared<UIContainer>("Column");
    column->setDirection(EWidgetBoxLayout::Vertical);
    scroll->addDetachedChild(column);

    auto wrap = std::make_shared<UIWrapPanel>("Wrap");
    wrap->setSpacing(8.0f);
    wrap->setLineSpacing(8.0f);
    wrap->setColumns(2);
    column->addDetachedChild(wrap);

    for (int i = 0; i < 6; ++i) {
        ASSERT_NE(attachTile(tree, *wrap, i, {100.0f, 40.0f}), nullptr);
    }
    tree.layout();

    // Three lines of 40 plus two 8px gaps is 136, past the 120 viewport, so the scroll has
    // somewhere to go. A collapsed content height leaves it at zero.
    EXPECT_GT(scroll->getMaxScrollOffset(), 0.0f) << "content height collapsed to one line";
}

TEST(WrapLayoutTest, TheDebugPanelChainReportsEveryLine)
{
    WidgetTree tree({.width = 900, .height = 600});

    // Mirrors EditorDebugImagesTab::rebuild's shell, built top-down the way the panel does:
    // a bordered body hosting a vertical scroll whose content is a column holding a grid.
    // Reproducing the shell matters -- the grid measured correctly on its own and still
    // clipped inside the panel.
    auto body = std::make_shared<UIBorder>("DebugImagesBodyInner");
    FCanvasSlotArgs bodyArgs;
    bodyArgs.fixedSize = {400.0f, 300.0f};   // far shorter than the content it will hold
    ASSERT_TRUE(tree.attachToLayer(WidgetTree::ELayer::Content, body, bodyArgs).valid());

    auto scroll = std::make_shared<UIScrollViewport>("DebugImagesScroll");
    body->addDetachedChild(scroll);

    auto root = std::make_shared<UIContainer>("DebugImagesRoot");
    root->setDirection(EWidgetBoxLayout::Vertical);
    root->setPadding({12.0f, 12.0f});
    scroll->addDetachedChild(root);

    auto contentHost = std::make_shared<UIContainer>("DebugImagesContent");
    contentHost->setDirection(EWidgetBoxLayout::Vertical);
    root->addDetachedChild(contentHost);
    if (auto* slot = root->getBoxSlot(*contentHost)) {
        slot->setSizeRule(EUIBoxSlotSizeRule::Fill);
    }

    auto grid = std::make_shared<UIWrapPanel>("Grid");
    grid->setColumns(2);
    grid->setSpacing(8.0f);
    grid->setLineSpacing(8.0f);
    contentHost->addDetachedChild(grid);
    if (auto* slot = contentHost->getBoxSlot(*grid)) {
        slot->setSizeRule(EUIBoxSlotSizeRule::Fill);
    }

    for (int i = 0; i < 18; ++i) {
        ASSERT_NE(attachTile(tree, *grid, i, {100.0f, 60.0f}), nullptr) << "tile " << i;
    }
    tree.layout();

    // Nine lines of 60 with eight 8px gaps is 604, past the 300 tall body. The scroll has to
    // be able to move, and the grid has to be that tall rather than one screen.
    EXPECT_GT(scroll->getMaxScrollOffset(), 0.0f) << "content height collapsed";
    EXPECT_FLOAT_EQ(grid->_layoutRect.extent.y, 604.0f);
}

TEST(WrapLayoutTest, APlainMeasureWrapsOnceTheLayoutHasBeenArranged)
{
    // A host that never passes a width still has to get the wrapped height: after one
    // arrange the layout knows how wide it actually is, and reporting a single line from
    // then on is what makes a panel size its content to one screen.
    WidgetTree tree({.width = 300, .height = 400});
    auto       wrap = std::make_shared<UIWrapPanel>("Wrap");
    wrap->setSpacing(10.0f);
    wrap->setLineSpacing(4.0f);
    FCanvasSlotArgs args;
    args.fixedSize = {250.0f, 400.0f};
    ASSERT_TRUE(tree.attachToLayer(WidgetTree::ELayer::Content, wrap, args).valid());
    for (int i = 0; i < 6; ++i) {
        ASSERT_NE(attachTile(tree, *wrap, i, {100.0f, 30.0f}), nullptr);
    }

    // Before any arrange nothing knows the width, so one line is the only honest answer.
    EXPECT_FLOAT_EQ(wrap->computeDesiredSize().y, 30.0f);

    tree.layout();

    // After the arrange told it how wide it is, the plain measure reports all three lines.
    EXPECT_FLOAT_EQ(wrap->computeDesiredSize().y, 98.0f);
}

TEST(WrapLayoutTest, ArrangingAtANewWidthInvalidatesTheMeasuredHeight)
{
    // The panel's real path: it is rebuilt while the tab still has no width, arranges once it
    // does, and nothing used to re-measure -- so it kept the one-line height until a scroll
    // happened to force another arrangement.
    WidgetTree tree({.width = 900, .height = 600});

    auto body = std::make_shared<UIBorder>("Body");
    FCanvasSlotArgs bodyArgs;
    bodyArgs.fixedSize = {0.0f, 0.0f};   // not sized yet, the state a fresh tab starts in
    ASSERT_TRUE(tree.attachToLayer(WidgetTree::ELayer::Content, body, bodyArgs).valid());

    auto scroll = std::make_shared<UIScrollViewport>("Scroll");
    body->addDetachedChild(scroll);

    auto root = std::make_shared<UIContainer>("Root");
    root->setDirection(EWidgetBoxLayout::Vertical);
    scroll->addDetachedChild(root);

    auto grid = std::make_shared<UIWrapPanel>("Grid");
    grid->setColumns(2);
    grid->setSpacing(8.0f);
    grid->setLineSpacing(8.0f);
    root->addDetachedChild(grid);
    for (int i = 0; i < 18; ++i) {
        ASSERT_NE(attachTile(tree, *grid, i, {100.0f, 60.0f}), nullptr);
    }
    tree.layout();   // no width yet: nothing can wrap

    // Now the tab is sized, as it is one frame after being opened.
    if (auto* slot = body->getSlot()->as<UICanvasSlot>()) {
        slot->setFixedSize({400.0f, 300.0f});
    }
    tree.layout();

    // Without the measure being invalidated by the width change, the grid keeps the height it
    // reported at width zero and the scroll never learns there is more content.
    EXPECT_FLOAT_EQ(grid->_layoutRect.extent.y, 604.0f);
    EXPECT_GT(scroll->getMaxScrollOffset(), 0.0f) << "the host never re-measured after resizing";
}

} // namespace ya::test
