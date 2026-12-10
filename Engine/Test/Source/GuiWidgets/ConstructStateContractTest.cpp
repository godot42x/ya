// Builder field writes: every direct `_widget->_field = value` in the DSL builders
// is one of three documented shapes (policy block in GUI/Declarative/BuilderBase.h):
// delegated to the widget setter, an authoring field with an attach / first-layout
// normalization, or pure storage. These cases pin the normalization point of every
// STATE field that is written directly, so a later "just poke the field" edit turns
// one of them red instead of shipping a stale widget.
//
// Windowless: no host and no swapchain. WidgetTree::layout(), buildSnapshot() and
// event dispatch are enough to exercise what consumes the fields.

#include "GUI/Declarative/Build.h"
#include "GUI/Widgets/Controls/SelectableRow.h"
#include "GUI/Widgets/Controls/Switch.h"
#include "GUI/Widgets/Controls/Text.h"
#include "GUI/Widgets/TextRaster.h"
#include "GUI/Widgets/UIFrameSnapshot.h"
#include "GUI/Widgets/WidgetTree.h"
#include "Render/Resources/FontManager.h"

#include "Core/Event.h"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <cstddef>
#include <memory>
#include <string>
#include <vector>

namespace ya
{
namespace
{

/// The content layer keeps its concrete type: ui::attach() selects the slot kind
/// from the host type, so widening this to UIElement* would lose the canvas slot.
auto contentLayer(WidgetTree& tree)
{
    return tree.getLayer(WidgetTree::ELayer::Content);
}

/// Dispatch coordinates travel as a WidgetEventContext (tree-local logical px).
WidgetEventContext pointAt(float x, float y)
{
    WidgetEventContext ctx;
    ctx.logicalPoint = {x, y};
    return ctx;
}

KeyPressedEvent makeKeyPress(EKey::T key)
{
    KeyPressedEvent event;
    event._keyCode = key;
    return event;
}

/// A synthetic face: the text cases need real metrics, and they are about which
/// authored field the measure/paint path reads, not about the font stack.
void registerProbeFont(uint32_t size, float advancePerChar, float lineHeight)
{
    auto font        = std::make_shared<Font>();
    font->fontSize   = static_cast<float>(size);
    font->lineHeight = lineHeight;
    font->ascent     = lineHeight * 0.8f;
    for (uint32_t cp = 32; cp < 127; ++cp) {
        Character ch;
        ch.size              = {static_cast<int>(advancePerChar), static_cast<int>(size)};
        ch.bearing           = {0, 0};
        ch.advance           = {advancePerChar, 0.0f};
        ch.designSize        = size;
        font->characters[cp] = ch;
    }
    FontManager::get()->registerFont(DEFAULT_RUNTIME_FONT_NAME, size, font);
}

std::size_t countItems(const UIFrameSnapshot& snapshot, UIFrameDrawItem::EKind kind)
{
    std::size_t count = 0;
    for (const UIFrameDrawItem& item : snapshot.items) {
        count += item.kind == kind ? 1u : 0u;
    }
    return count;
}

} // namespace

// === UISwitch::_bChecked: normalized by onAttached() =========================
//
// The builder writes the value directly because UISwitch::setChecked dispatches
// _onChanged (a presented value must not re-enter as an edit). Setter and field
// share this rule today; the case pins the normalization point, so a builder that
// started calling setChecked(dispatch) would turn it red.

TEST(BuilderConstructStateTest, SwitchBuildTimeCheckedSettlesTheKnobAtAttach)
{
    WidgetTree tree({.width = 200, .height = 100});
    auto sw = ui::toggle("BuildSwitch").setTrackSize({30.0f, 16.0f}).setTransitionSeconds(0.0f).setChecked(true);
    UISwitch* live = &sw.widget();

    EXPECT_TRUE(live->isChecked());
    EXPECT_FLOAT_EQ(live->getProgress(), 0.0f);   // not normalized before the widget joins a tree

    const UIElementRef root = std::move(sw).release();
    (void)ui::attach(tree, *contentLayer(tree), root, ui::canvasSlot().size({60.0f, 20.0f}));

    // Normalization point: UISwitch::onAttached() lands the knob on the authored value.
    EXPECT_FLOAT_EQ(live->getProgress(), 1.0f);
}

// === UISwitch::_trackSize: normalized by the first applyAssignedLayout() =====

TEST(BuilderConstructStateTest, SwitchBuildTimeTrackSizeIsNormalizedAtFirstLayout)
{
    WidgetTree tree({.width = 200, .height = 100});
    auto sw = ui::toggle("SizedSwitch").setTrackSize({30.0f, 16.0f}).setTransitionSeconds(0.0f);
    UISwitch* live = &sw.widget();

    // The constructor padded the content box for the DEFAULT track; the authored
    // size is not consumed until the host is laid out.
    nlohmann::json before;
    live->appendRuntimeLayoutDiagnostics(before);
    EXPECT_FLOAT_EQ(before["padding"]["left"].get<float>(), 42.0f);

    const UIElementRef root = std::move(sw).release();
    (void)ui::attach(tree, *contentLayer(tree), root, ui::canvasSlot().size({60.0f, 20.0f}));
    tree.layout();

    // Normalization point: UISwitch::applyAssignedLayout() -> syncContentPadding().
    nlohmann::json after;
    live->appendRuntimeLayoutDiagnostics(after);
    EXPECT_FLOAT_EQ(after["padding"]["left"].get<float>(), 38.0f);
}

// === UISelectableRow::_itemId: read when the row reports a gesture ==========

TEST(BuilderConstructStateTest, SelectableRowBuilderItemIdReachesTheSelectHandler)
{
    WidgetTree tree({.width = 200, .height = 100});
    std::string selected;
    auto        row = ui::selectableRow("PickRow")
                          .setItemId("alpha")
                          .setOnSelect([&selected](const std::string& itemId) { selected = itemId; })
                          .child(ui::text("PickRowLabel").setText("Alpha"));
    auto column = ui::column("PickColumn");
    column.child(row, ui::boxSlot().preferredSize({0.0f, 24.0f}));
    const UIElementRef root = std::move(column).release();
    (void)ui::attach(tree, *contentLayer(tree), root, ui::canvasSlot().size({120.0f, 24.0f}));
    tree.layout();

    // The row copies _itemId before calling the handler; nothing is derived from it
    // at attach time, so the authored value is exactly what the gesture reports.
    (void)tree.dispatchEvent(MouseButtonPressedEvent(EMouse::Left), pointAt(20.0f, 12.0f));
    EXPECT_EQ(selected, "alpha");
}

// === UIElement::_focusPolicy: read on every traversal =======================

TEST(BuilderConstructStateTest, FocusPolicyBuilderFeedsTabTraversal)
{
    WidgetTree tree({.width = 200, .height = 100});
    auto page = ui::column("FocusPage").child(
        ui::text("FocusTarget").setText("Tab"), ui::boxSlot().preferredSize({0.0f, 24.0f}));
    (void)ui::attach(tree, *contentLayer(tree), std::move(page).release(), ui::canvasSlot().size({120.0f, 24.0f}));
    tree.layout();

    // A plain text is not focusable by default; the authored policy is what the
    // traversal reads (WidgetTree::collectFocusables walks the live tree and keeps
    // no cached list). Tab is the public route into that walk.
    (void)tree.dispatchEvent(makeKeyPress(EKey::Tab), pointAt(0.0f, 0.0f));
    EXPECT_EQ(tree.getFocused(), nullptr);

    auto focusable = ui::text("FocusTarget").setText("Tab").setFocusPolicy(EWidgetFocusPolicy::Focusable);
    const UIElementRef root = std::move(focusable).release();
    (void)ui::attach(tree, *contentLayer(tree), root, ui::canvasSlot().offset({0.0f, 40.0f}).size({120.0f, 24.0f}));
    tree.layout();

    (void)tree.dispatchEvent(makeKeyPress(EKey::Tab), pointAt(0.0f, 0.0f));
    ASSERT_NE(tree.getFocused(), nullptr);
    EXPECT_EQ(tree.getFocused()->_stableKey, "FocusTarget");
}

// === UIText authored presentation fields: read by measure and paint ========
//
// UIText keeps alignment / fill / wrap as authored fields (no setters), and both
// computeIntrinsicSize() and paintSelf() read them directly, so the first
// measure/paint after attach is the authored state.

TEST(BuilderConstructStateTest, TextBuilderWrapDrivesTheMeasuredHeight)
{
    registerProbeFont(91, 10.0f, 50.0f);

    auto plain = ui::text("PlainText").setText("AAAAA").setFontSize(91);
    auto wrap  = ui::text("WrapText").setText("AAAAA").setFontSize(91).setWrap(true).setMaxWrapWidth(30.0f);

    EXPECT_FLOAT_EQ(plain.widget().computeDesiredSize().x, 50.0f);
    EXPECT_FLOAT_EQ(plain.widget().computeDesiredSize().y, 50.0f);
    // 5 glyphs at 10px: three per authored wrap width, so two 50px lines.
    EXPECT_FLOAT_EQ(wrap.widget().computeDesiredSize().x, 30.0f);
    EXPECT_FLOAT_EQ(wrap.widget().computeDesiredSize().y, 100.0f);
}

TEST(BuilderConstructStateTest, TextBuilderWrapAndBackgroundDriveThePaintedItems)
{
    registerProbeFont(91, 10.0f, 50.0f);

    WidgetTree plainTree({.width = 200, .height = 100});
    auto plainPage = ui::column("PlainPage").child(ui::text("PlainText").setText("AAAAA").setFontSize(91),
                                                  ui::boxSlot().preferredSize({100.0f, 50.0f}));
    (void)ui::attach(plainTree, *contentLayer(plainTree), std::move(plainPage).release(),
                     ui::canvasSlot().size({100.0f, 50.0f}));
    const UIFrameSnapshot plain = plainTree.buildSnapshot(UIFrameBuildContext{});
    EXPECT_EQ(countItems(plain, UIFrameDrawItem::EKind::Text), 1u);
    EXPECT_EQ(plain.items.size(), 1u);

    WidgetTree decoratedTree({.width = 200, .height = 100});
    auto decoratedPage = ui::column("DecoratedPage").child(
        ui::text("DecoratedText")
            .setText("AAAAA")
            .setFontSize(91)
            .setColor({1.0f, 1.0f, 1.0f, 1.0f})
            .setWrap(true)
            .setMaxWrapWidth(30.0f)
            .setFillBackground(true),
        ui::boxSlot().preferredSize({100.0f, 50.0f}));
    (void)ui::attach(decoratedTree, *contentLayer(decoratedTree), std::move(decoratedPage).release(),
                     ui::canvasSlot().size({100.0f, 50.0f}));
    const UIFrameSnapshot decorated = decoratedTree.buildSnapshot(UIFrameBuildContext{});
    // One text item per wrapped line, plus the backdrop brush the fill flag adds.
    EXPECT_EQ(countItems(decorated, UIFrameDrawItem::EKind::Text), 2u);
    EXPECT_EQ(decorated.items.size(), 3u);
}

TEST(BuilderConstructStateTest, TextBuilderAlignmentDrivesThePaintedPosition)
{
    registerProbeFont(91, 10.0f, 50.0f);

    WidgetTree tree({.width = 200, .height = 200});
    auto       page = ui::column("AlignPage")
                          .child(ui::text("TopLeftText")
                                     .setText("AA")
                                     .setFontSize(91)
                                     .setHAlign(EWidgetAlignH::Left)
                                     .setVAlign(EWidgetAlignV::Top),
                                 ui::boxSlot().preferredSize({100.0f, 50.0f}))
                          .child(ui::text("CenterBottomText")
                                     .setText("AA")
                                     .setFontSize(91)
                                     .setHAlign(EWidgetAlignH::Center)
                                     .setVAlign(EWidgetAlignV::Bottom),
                                 ui::boxSlot().preferredSize({100.0f, 50.0f}));
    (void)ui::attach(tree, *contentLayer(tree), std::move(page).release(), ui::canvasSlot().size({100.0f, 100.0f}));
    const UIFrameSnapshot snapshot = tree.buildSnapshot(UIFrameBuildContext{});

    const UIFrameDrawItem* top    = nullptr;
    const UIFrameDrawItem* bottom = nullptr;
    for (const UIFrameDrawItem& item : snapshot.items) {
        if (item.kind != UIFrameDrawItem::EKind::Text || item.text != "AA") {
            continue;
        }
        (item.pos.y < 25.0f ? top : bottom) = &item;
    }
    ASSERT_NE(top, nullptr);
    ASSERT_NE(bottom, nullptr);
    // Left/Top: the glyph run starts on the rect origin. Center: (100 - 20) / 2.
    EXPECT_NEAR(top->pos.x, 0.0f, 0.51f);
    EXPECT_NEAR(top->pos.y, 0.0f, 0.51f);
    EXPECT_NEAR(bottom->pos.x, 40.0f, 0.51f);
    // Bottom-aligned: the run is pushed down inside its 50px row instead of starting
    // at its top edge (the exact offset is the resolved font's line height).
    EXPECT_GT(bottom->pos.y, 50.0f);
    EXPECT_LE(bottom->pos.y, 100.0f);
}

} // namespace ya
