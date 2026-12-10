// Per-slot evidence for the "copy the callback before calling it" rule.
//
// The rule exists for one reason: a handler may rewire or clear the slot it is
// being invoked through while it runs, which destroys the closure that is still
// executing. In a single-threaded UI this is not a race - it is the handler
// reaching back through its own widget.
//
// Every slot below runs two phases with the same probe:
//   GREEN - the control's real call path. The probe closure holds ONE owning copy
//           of a shared token and, from inside the handler, rewires the slot it
//           was reached through. The call site's copy keeps the closure alive, so
//           the token still has 2 owners after the rewire (the test's + the copy).
//   RED   - the pre-fix call shape: the slot's std::function is invoked directly.
//           Nothing else owns the closure, so the rewire destroys it and only the
//           test's token is left (1 owner).
//
// The probe reads everything it needs through a file-scope pointer after the
// rewire, so the RED phase is a clean observation rather than a use-after-free
// read of the freed closure.
//
// Slots whose only writer is not reachable from any callback (file-local widget
// classes in ColorEdit.cpp) have no RED and no test here: their copies were
// deleted instead; see the task report.
//
// Driver self-check before adding a case (each of these has silently produced a
// dead GREEN in this file's history):
//  1. Does the API actually notify?  (setter equal-state early return, default state)
//  2. Does the control's gate accept this event?  (hit rect, focus, click count, pressed/running flags)
//  3. Is this the host route?  direct handleInputEvent vs tree.dispatchEvent (pointer session, capture, bViaCapture)

#include "Core/Event.h"

#include "GUI/Binding/Reactive.h"
#include "GUI/Widgets/WidgetTree.h"
#include "Render/Resources/FontManager.h"
#include "GUI/Widgets/Controls/CheckBox.h"
#include "GUI/Widgets/Controls/ColorEdit.h"
#include "GUI/Widgets/Controls/ComboBox.h"
#include "GUI/Widgets/Controls/Container.h"
#include "GUI/Widgets/Controls/DockSpace/DockFloatingWindow.h"
#include "GUI/Widgets/Controls/DockSpace/DockNode.h"
#include "GUI/Widgets/Controls/DragFloat.h"
#include "GUI/Widgets/Controls/Expander.h"
#include "GUI/Widgets/Controls/Menu.h"
#include "GUI/Widgets/Controls/MenuBar.h"
#include "GUI/Widgets/Controls/RadioButton.h"
#include "GUI/Widgets/Controls/SearchComboBox.h"
#include "GUI/Widgets/Controls/SelectableRow.h"
#include "GUI/Widgets/Controls/Slider.h"
#include "GUI/Widgets/Controls/SpinBox.h"
#include "GUI/Widgets/Controls/SplitPane.h"
#include "GUI/Widgets/Controls/Switch.h"
#include "GUI/Widgets/Controls/TabBar.h"
#include "GUI/Widgets/Controls/TableGrid.h"
#include "GUI/Widgets/Controls/TextField.h"
#include "GUI/Widgets/Controls/TreeView.h"

#include <gtest/gtest.h>

#include <format>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace ya
{
namespace
{

struct FSelfRewireProbe
{
    std::shared_ptr<int>  token    = std::make_shared<int>(0);
    long                  observed = -1;
    std::function<void()> rewire;
};

FSelfRewireProbe* g_probe = nullptr;

struct FProbeScope
{
    explicit FProbeScope(FSelfRewireProbe& probe) { g_probe = &probe; }
    ~FProbeScope() { g_probe = nullptr; }
};

/// Handler owning one copy of the probe token. It rewires the slot it is reached
/// through and records how many owners the token has left. Only the file-scope
/// probe is read after the rewire.
template <typename... Args>
std::function<void(Args...)> armedProbe()
{
    return [keep = g_probe->token](Args...)
    {
        FSelfRewireProbe* const probe = g_probe;
        (void)keep; // the owning copy that dies with this closure
        probe->rewire();
        probe->observed = static_cast<long>(probe->token.use_count());
    };
}

/// GREEN: the call site's copy adds one owner on top of the test token.
constexpr long kGreenOwners = 2;
/// RED control: the running closure had no other owner and is now destroyed.
constexpr long kRedOwners = 1;

template <typename Arm, typename Drive>
long runPhase(FSelfRewireProbe& probe, Arm&& arm, Drive&& drive)
{
    FProbeScope scope{probe};
    probe.observed = -1;
    arm();
    drive();
    return probe.observed;
}

// --- Synthetic font injection (same recipe as WidgetLayoutTest) --------------
// The floating-window fixture measures its title strip; without a registered font
// every measurement is zero and the header collapses to no hit area.
std::shared_ptr<Font> makeSyntheticFont(float fontSize, float advancePerChar)
{
    auto font        = std::make_shared<Font>();
    font->fontSize   = fontSize;
    font->lineHeight = fontSize * 1.25f;
    font->ascent     = fontSize;
    font->descent    = fontSize * 0.25f;
    for (uint32_t cp = 32; cp < 127; ++cp)
    {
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

void registerSyntheticFont(uint32_t fontSize = 16, float advancePerChar = 8.0f)
{
    FontManager::get()->registerFont(DEFAULT_RUNTIME_FONT_NAME, fontSize,
                                     makeSyntheticFont(static_cast<float>(fontSize), advancePerChar));
}

WidgetEventContext pointAt(float x, float y)
{
    WidgetEventContext ctx;
    ctx.logicalPoint = {x, y};
    return ctx;
}

/// A point routed as if the widget held pointer capture, so a press reaches the
/// widget without arranging layout.
WidgetEventContext captureAt(float x, float y)
{
    WidgetEventContext ctx;
    ctx.logicalPoint = {x, y};
    ctx.bViaCapture = true;
    return ctx;
}

FCanvasSlotArgs slotAt(float x, float y, float width, float height)
{
    FCanvasSlotArgs args;
    args.offset    = {x, y};
    args.fixedSize = {width, height};
    return args;
}

KeyPressedEvent keyPress(EKey::T key)
{
    KeyPressedEvent event;
    event._keyCode = key;
    return event;
}

glm::vec2 rectCenter(const Rect2D& rect)
{
    return rect.pos + rect.extent * 0.5f;
}

std::string describeRect(const Rect2D& rect)
{
    return std::format("[{},{} {}x{}]", rect.pos.x, rect.pos.y, rect.extent.x, rect.extent.y);
}

} // namespace

// ============================================================================
// Simple value controls
// ============================================================================

TEST(HandlerSnapshotEvidenceTest, SwitchChangedHandlerSurvivesItsOwnRewire)
{
    auto toggle = std::make_shared<UISwitch>("Toggle");
    FSelfRewireProbe probe;
    probe.rewire = [&] { toggle->_onChanged = nullptr; };

    EXPECT_EQ(runPhase(probe, [&] { toggle->_onChanged = armedProbe<bool>(); },
                       [&] { toggle->setChecked(true); }),
              kGreenOwners)
        << "setChecked() must keep the running closure alive";
    EXPECT_EQ(runPhase(probe, [&] { toggle->_onChanged = armedProbe<bool>(); },
                       [&] { toggle->_onChanged(false); }),
              kRedOwners)
        << "without the call-site copy the closure dies inside its own call";
    EXPECT_EQ(probe.token.use_count(), 1);
}

TEST(HandlerSnapshotEvidenceTest, CheckBoxChangedHandlerSurvivesItsOwnRewire)
{
    auto box = std::make_shared<UICheckBox>("Box");
    FSelfRewireProbe probe;
    probe.rewire = [&] { box->_onChanged = nullptr; };

    EXPECT_EQ(runPhase(probe, [&] { box->_onChanged = armedProbe<bool>(); },
                       [&] { box->handleInputEvent(keyPress(EKey::Space), pointAt(0.0f, 0.0f)); }),
              kGreenOwners);
    EXPECT_EQ(runPhase(probe, [&] { box->_onChanged = armedProbe<bool>(); },
                       [&] { box->_onChanged(true); }),
              kRedOwners);
    EXPECT_EQ(probe.token.use_count(), 1);
}

TEST(HandlerSnapshotEvidenceTest, RadioButtonSelectHandlerSurvivesItsOwnRewire)
{
    auto radio = std::make_shared<UIRadioButton>("Radio");
    FSelfRewireProbe probe;
    probe.rewire = [&] { radio->_onSelect = nullptr; };

    // Keyboard site.
    EXPECT_EQ(runPhase(probe, [&] { radio->_onSelect = armedProbe<UIRadioButton*>(); },
                       [&] { radio->handleInputEvent(keyPress(EKey::Space), pointAt(0.0f, 0.0f)); }),
              kGreenOwners);
    // Pointer site.
    EXPECT_EQ(runPhase(probe, [&] { radio->_onSelect = armedProbe<UIRadioButton*>(); },
                       [&] {
                           radio->handleInputEvent(MouseButtonPressedEvent(EMouse::Left),
                                                   pointAt(0.0f, 0.0f));
                       }),
              kGreenOwners);
    EXPECT_EQ(runPhase(probe, [&] { radio->_onSelect = armedProbe<UIRadioButton*>(); },
                       [&] { radio->_onSelect(radio.get()); }),
              kRedOwners);
    EXPECT_EQ(probe.token.use_count(), 1);
}

TEST(HandlerSnapshotEvidenceTest, ComboBoxSelectionHandlerSurvivesItsOwnRewire)
{
    auto combo     = std::make_shared<UIComboBox>("Combo");
    combo->_items  = {"one", "two"};
    FSelfRewireProbe probe;
    probe.rewire = [&] { combo->_onSelectionChanged = nullptr; };

    EXPECT_EQ(runPhase(probe, [&] { combo->_onSelectionChanged = armedProbe<int>(); },
                       [&] { combo->setSelectedIndex(0); }),
              kGreenOwners);
    EXPECT_EQ(runPhase(probe, [&] { combo->_onSelectionChanged = armedProbe<int>(); },
                       [&] { combo->_onSelectionChanged(1); }),
              kRedOwners);
    EXPECT_EQ(probe.token.use_count(), 1);
}

TEST(HandlerSnapshotEvidenceTest, SliderChangedHandlerSurvivesItsOwnRewire)
{
    auto slider = std::make_shared<UISlider>("Slider");
    FSelfRewireProbe probe;
    probe.rewire = [&] { slider->_onValueChanged = nullptr; };

    EXPECT_EQ(runPhase(probe, [&] { slider->_onValueChanged = armedProbe<float>(); },
                       [&] { slider->setValue(0.25f); }),
              kGreenOwners);
    EXPECT_EQ(runPhase(probe, [&] { slider->_onValueChanged = armedProbe<float>(); },
                       [&] { slider->_onValueChanged(0.5f); }),
              kRedOwners);
    EXPECT_EQ(probe.token.use_count(), 1);
}

TEST(HandlerSnapshotEvidenceTest, SpinBoxChangedHandlerSurvivesItsOwnRewire)
{
    auto box = std::make_shared<UISpinBox>("Spin");
    FSelfRewireProbe probe;
    probe.rewire = [&] { box->_onValueChanged = nullptr; };

    EXPECT_EQ(runPhase(probe, [&] { box->_onValueChanged = armedProbe<float>(); },
                       [&] { box->setValue(1.0f); }),
              kGreenOwners);
    EXPECT_EQ(runPhase(probe, [&] { box->_onValueChanged = armedProbe<float>(); },
                       [&] { box->_onValueChanged(2.0f); }),
              kRedOwners);
    EXPECT_EQ(probe.token.use_count(), 1);
}

TEST(HandlerSnapshotEvidenceTest, ExpanderChangedHandlerSurvivesItsOwnRewire)
{
    auto expander = std::make_shared<UIExpander>("Expander");
    // UIExpander starts expanded (_bExpanded = true) and setExpanded() early-returns
    // when the state does not change, so the GREEN driver must be a real
    // transition: collapse it (true -> false) is the one that notifies.
    ASSERT_TRUE(expander->isExpanded()) << "fixture assumes the default expanded state";
    FSelfRewireProbe probe;
    probe.rewire = [&] { expander->_onExpandedChanged = nullptr; };

    EXPECT_EQ(runPhase(probe, [&] { expander->_onExpandedChanged = armedProbe<bool>(); },
                       [&] { expander->setExpanded(false); }),
              kGreenOwners);
    EXPECT_EQ(runPhase(probe, [&] { expander->_onExpandedChanged = armedProbe<bool>(); },
                       [&] { expander->_onExpandedChanged(false); }),
              kRedOwners);
    EXPECT_EQ(probe.token.use_count(), 1);
}

TEST(HandlerSnapshotEvidenceTest, ColorEditChangedHandlerSurvivesItsOwnRewire)
{
    auto edit = std::make_shared<UIColorEdit>("Color");
    FSelfRewireProbe probe;
    probe.rewire = [&] { edit->_onColorChanged = nullptr; };

    EXPECT_EQ(runPhase(probe, [&] { edit->_onColorChanged = armedProbe<const glm::vec4&>(); },
                       [&] { edit->setColor({0.2f, 0.3f, 0.4f, 1.0f}); }),
              kGreenOwners);
    EXPECT_EQ(runPhase(probe, [&] { edit->_onColorChanged = armedProbe<const glm::vec4&>(); },
                       [&] { edit->_onColorChanged(glm::vec4{1.0f}); }),
              kRedOwners);
    EXPECT_EQ(probe.token.use_count(), 1);
}

// ============================================================================
// Text input
// ============================================================================

TEST(HandlerSnapshotEvidenceTest, TextFieldTextChangedHandlerSurvivesItsOwnRewire)
{
    auto field = std::make_shared<UITextField>("Field");
    field->onFocusGained(false);
    FSelfRewireProbe probe;
    probe.rewire = [&] { field->_onTextChanged = nullptr; };

    EXPECT_EQ(runPhase(probe, [&] { field->_onTextChanged = armedProbe<const std::string&>(); },
                       [&] { field->handleInputEvent(KeyTypedEvent("ab"), pointAt(0.0f, 0.0f)); }),
              kGreenOwners);
    EXPECT_EQ(runPhase(probe, [&] { field->_onTextChanged = armedProbe<const std::string&>(); },
                       [&] { field->_onTextChanged(std::string{"x"}); }),
              kRedOwners);
    EXPECT_EQ(probe.token.use_count(), 1);
}

TEST(HandlerSnapshotEvidenceTest, TextFieldCommitHandlerSurvivesItsOwnRewire)
{
    auto field = std::make_shared<UITextField>("Field");
    field->onFocusGained(false);
    FSelfRewireProbe probe;
    probe.rewire = [&] { field->_onCommit = nullptr; };

    // Enter commit.
    EXPECT_EQ(runPhase(probe, [&] { field->_onCommit = armedProbe<const std::string&>(); },
                       [&] { field->handleInputEvent(keyPress(EKey::Enter), pointAt(0.0f, 0.0f)); }),
              kGreenOwners);
    // Focus-loss commit (host-driven, not routed).
    EXPECT_EQ(runPhase(probe, [&] { field->_onCommit = armedProbe<const std::string&>(); },
                       [&] { field->onFocusLost(); }),
              kGreenOwners);
    EXPECT_EQ(runPhase(probe, [&] { field->_onCommit = armedProbe<const std::string&>(); },
                       [&] { field->_onCommit(std::string{"y"}); }),
              kRedOwners);
    EXPECT_EQ(probe.token.use_count(), 1);
}

// ============================================================================
// Selectable row (several slots, one release gesture)
// ============================================================================

TEST(HandlerSnapshotEvidenceTest, SelectableRowSelectHandlerSurvivesItsOwnRewire)
{
    auto row    = std::make_shared<UISelectableRow>("Row");
    row->_itemId = "row-a";
    FSelfRewireProbe probe;
    probe.rewire = [&] { row->_onSelect = nullptr; };

    EXPECT_EQ(runPhase(probe, [&] { row->_onSelect = armedProbe<const std::string&>(); },
                       [&] {
                           row->handleInputEvent(MouseButtonPressedEvent(EMouse::Left),
                                                 captureAt(10.0f, 10.0f));
                       }),
              kGreenOwners);
    EXPECT_EQ(runPhase(probe, [&] { row->_onSelect = armedProbe<const std::string&>(); },
                       [&] { row->_onSelect(std::string{"row-a"}); }),
              kRedOwners);
    EXPECT_EQ(probe.token.use_count(), 1);
}

TEST(HandlerSnapshotEvidenceTest, SelectableRowActivateHandlerSurvivesItsOwnRewire)
{
    auto row    = std::make_shared<UISelectableRow>("Row");
    row->_itemId = "row-a";
    FSelfRewireProbe probe;
    probe.rewire = [&] { row->_onActivate = nullptr; };

    // Keyboard site.
    EXPECT_EQ(runPhase(probe, [&] { row->_onActivate = armedProbe<const std::string&>(); },
                       [&] { row->handleInputEvent(keyPress(EKey::Enter), pointAt(0.0f, 0.0f)); }),
              kGreenOwners);
    // Release site (press first so the release completes the gesture).
    EXPECT_EQ(runPhase(probe, [&] { row->_onActivate = armedProbe<const std::string&>(); },
                       [&] {
                           row->handleInputEvent(MouseButtonPressedEvent(EMouse::Left),
                                                 captureAt(10.0f, 10.0f));
                           row->handleInputEvent(MouseButtonReleasedEvent(EMouse::Left),
                                                 captureAt(10.0f, 10.0f));
                       }),
              kGreenOwners);
    EXPECT_EQ(runPhase(probe, [&] { row->_onActivate = armedProbe<const std::string&>(); },
                       [&] { row->_onActivate(std::string{"row-a"}); }),
              kRedOwners);
    EXPECT_EQ(probe.token.use_count(), 1);
}

TEST(HandlerSnapshotEvidenceTest, SelectableRowDoubleClickHandlerSurvivesItsOwnRewire)
{
    auto row    = std::make_shared<UISelectableRow>("Row");
    row->_itemId = "row-a";
    FSelfRewireProbe probe;
    probe.rewire = [&] { row->_onDoubleClick = nullptr; };

    EXPECT_EQ(runPhase(probe, [&] { row->_onDoubleClick = armedProbe<const std::string&>(); },
                       [&] {
                           MouseButtonPressedEvent press(EMouse::Left);
                           press._clickCount = 2;
                           row->handleInputEvent(press, captureAt(10.0f, 10.0f));
                           row->handleInputEvent(MouseButtonReleasedEvent(EMouse::Left),
                                                 captureAt(10.0f, 10.0f));
                       }),
              kGreenOwners)
        << "release must deliver the double-click configured when the press arrived";
    EXPECT_EQ(runPhase(probe, [&] { row->_onDoubleClick = armedProbe<const std::string&>(); },
                       [&] { row->_onDoubleClick(std::string{"row-a"}); }),
              kRedOwners);
    EXPECT_EQ(probe.token.use_count(), 1);
}

TEST(HandlerSnapshotEvidenceTest, SelectableRowDropHandlerSurvivesItsOwnRewire)
{
    WidgetTree tree({.width = 300, .height = 200});
    auto       row = std::make_shared<UISelectableRow>("Row");
    (void)tree.attachToLayer(WidgetTree::ELayer::Content, row, slotAt(0.0f, 0.0f, 100.0f, 24.0f));
    row->_itemId     = "row-a";
    row->_bDraggable = true;
    row->_layoutRect = Rect2D{.pos = {0.0f, 0.0f}, .extent = {100.0f, 24.0f}};

    FSelfRewireProbe probe;
    probe.rewire = [&] { row->_onDropped = nullptr; };
    EXPECT_EQ(runPhase(probe, [&] { row->_onDropped = armedProbe<const std::string&>(); },
                       [&] {
                           const auto operation =
                               UIDragDropOperation::make("from", "from", "ya.selectable.row");
                           (void)tree.dropExternal(*operation, glm::vec2{50.0f, 12.0f});
                       }),
              kGreenOwners);
    EXPECT_EQ(runPhase(probe, [&] { row->_onDropped = armedProbe<const std::string&>(); },
                       [&] { row->_onDropped(std::string{"from"}); }),
              kRedOwners);
    EXPECT_EQ(probe.token.use_count(), 1);
}

// ============================================================================
// Drag float (value + gesture ends)
// ============================================================================

TEST(HandlerSnapshotEvidenceTest, DragFloatValueHandlerSurvivesItsOwnRewire)
{
    auto field = std::make_shared<UIDragFloat>("Drag");
    FSelfRewireProbe probe;
    probe.rewire = [&] { field->_onValueChanged = nullptr; };

    EXPECT_EQ(runPhase(probe, [&] { field->_onValueChanged = armedProbe<float>(); },
                       [&] { field->setValue(1.0f); }),
              kGreenOwners);
    EXPECT_EQ(runPhase(probe, [&] { field->_onValueChanged = armedProbe<float>(); },
                       [&] { field->_onValueChanged(2.0f); }),
              kRedOwners);
    EXPECT_EQ(probe.token.use_count(), 1);
}

TEST(HandlerSnapshotEvidenceTest, DragFloatGestureHandlersSurviveTheirOwnRewire)
{
    auto field = std::make_shared<UIDragFloat>("Drag");
    FSelfRewireProbe probe;

    // Gesture start.
    probe.rewire = [&] { field->_onDragBegan = nullptr; };
    EXPECT_EQ(runPhase(probe, [&] { field->_onDragBegan = armedProbe<>(); },
                       [&] {
                           field->handleInputEvent(MouseButtonPressedEvent(EMouse::Left),
                                                   captureAt(10.0f, 10.0f));
                       }),
              kGreenOwners);
    EXPECT_EQ(runPhase(probe, [&] { field->_onDragBegan = armedProbe<>(); },
                       [&] { field->_onDragBegan(); }),
              kRedOwners);

    // Gesture end (release after a press).
    probe.rewire = [&] { field->_onDragEnded = nullptr; };
    EXPECT_EQ(runPhase(probe, [&] { field->_onDragEnded = armedProbe<>(); },
                       [&] {
                           field->handleInputEvent(MouseButtonPressedEvent(EMouse::Left),
                                                   captureAt(10.0f, 10.0f));
                           field->handleInputEvent(MouseButtonReleasedEvent(EMouse::Left),
                                                   captureAt(10.0f, 10.0f));
                       }),
              kGreenOwners);
    EXPECT_EQ(runPhase(probe, [&] { field->_onDragEnded = armedProbe<>(); },
                       [&] { field->_onDragEnded(); }),
              kRedOwners);
    EXPECT_EQ(probe.token.use_count(), 1);
}

// ============================================================================
// Menu bar
// ============================================================================

TEST(HandlerSnapshotEvidenceTest, MenuBarItemActivateHandlerSurvivesItsOwnRewire)
{
    auto bar = std::make_shared<UIMenuBar>("Bar");
    UIMenuBarItem* item = bar->addItem("File", nullptr);
    ASSERT_NE(item, nullptr);

    FSelfRewireProbe probe;
    probe.rewire = [&] { item->_onActivate = nullptr; };

    EXPECT_EQ(runPhase(probe, [&] { item->_onActivate = armedProbe<>(); },
                       [&] { item->handleInputEvent(keyPress(EKey::Enter), pointAt(0.0f, 0.0f)); }),
              kGreenOwners);
    EXPECT_EQ(runPhase(probe, [&] { item->_onActivate = armedProbe<>(); },
                       [&] {
                           item->handleInputEvent(MouseButtonPressedEvent(EMouse::Left),
                                                  captureAt(0.0f, 0.0f));
                       }),
              kGreenOwners);
    EXPECT_EQ(runPhase(probe, [&] { item->_onActivate = armedProbe<>(); },
                       [&] { item->_onActivate(); }),
              kRedOwners);
    EXPECT_EQ(probe.token.use_count(), 1);
}

TEST(HandlerSnapshotEvidenceTest, MenuBarHoverEnterHandlerSurvivesItsOwnRewire)
{
    auto bar = std::make_shared<UIMenuBar>("Bar");
    UIMenuBarItem* item = bar->addItem("File", nullptr);
    ASSERT_NE(item, nullptr);

    FSelfRewireProbe probe;
    probe.rewire = [&] { item->_onHoveredEnter = nullptr; };

    EXPECT_EQ(runPhase(probe, [&] { item->_onHoveredEnter = armedProbe<UIMenuBarItem*>(); },
                       [&] { item->onPointerEnter(); }),
              kGreenOwners);
    EXPECT_EQ(runPhase(probe, [&] { item->_onHoveredEnter = armedProbe<UIMenuBarItem*>(); },
                       [&] { item->_onHoveredEnter(item); }),
              kRedOwners);
    EXPECT_EQ(probe.token.use_count(), 1);
}

TEST(HandlerSnapshotEvidenceTest, MenuBarMenuSwitchActivatesTheHoveredItem)
{
    // The bar's hover path opens the hovered entry's menu by calling that item's
    // _onActivate from inside another item's hover callback.
    WidgetTree tree({.width = 400, .height = 300});
    auto       bar = std::make_shared<UIMenuBar>("Bar");
    (void)tree.attachToLayer(WidgetTree::ELayer::Content, bar, slotAt(0.0f, 0.0f, 300.0f, 24.0f));
    const auto factory = []() { return UIMenu::create({}); };
    UIMenuBarItem* first  = bar->addItem("First", factory);
    UIMenuBarItem* second = bar->addItem("Second", factory);
    ASSERT_NE(first, nullptr);
    ASSERT_NE(second, nullptr);

    // Open the first entry's menu, so hovering the second one switches menus.
    ASSERT_TRUE(first->handleInputEvent(keyPress(EKey::Enter), pointAt(0.0f, 0.0f)));

    FSelfRewireProbe probe;
    probe.rewire = [&] { second->_onActivate = nullptr; };
    EXPECT_EQ(runPhase(probe, [&] { second->_onActivate = armedProbe<>(); },
                       [&] { second->onPointerEnter(); }),
              kGreenOwners);
    EXPECT_EQ(probe.token.use_count(), 1);
}

// ============================================================================
// Menu items
// ============================================================================

TEST(HandlerSnapshotEvidenceTest, MenuItemHoverAndActionHandlersSurviveTheirOwnRewire)
{
    auto menu = UIMenu::create({
        UIMenu::FItem{.label = "One"},
        UIMenu::FItem{.label = "Two"},
    });
    ASSERT_NE(menu, nullptr);
    ASSERT_EQ(menu->menuItems().size(), 2u);
    UIMenuItem* one = menu->menuItems()[0];
    UIMenuItem* two = menu->menuItems()[1];
    one->_layoutRect = Rect2D{.pos = {0.0f, 0.0f}, .extent = {100.0f, 20.0f}};
    two->_layoutRect = Rect2D{.pos = {0.0f, 0.0f}, .extent = {100.0f, 20.0f}};
    two->_bShowsSubmenu = true;

    FSelfRewireProbe probe;

    // Hover on a plain item.
    probe.rewire = [&] { one->_onHovered = nullptr; };
    EXPECT_EQ(runPhase(probe, [&] { one->_onHovered = armedProbe<UIMenuItem*>(); },
                       [&] {
                           one->handleInputEvent(MouseMoveEvent(5.0f, 5.0f), pointAt(5.0f, 5.0f));
                       }),
              kGreenOwners);
    // Press on a submenu item reports through the hover slot. The rewire has to
    // clear THIS slot (two), not the one from the phase above.
    probe.rewire = [&] { two->_onHovered = nullptr; };
    EXPECT_EQ(runPhase(probe, [&] { two->_onHovered = armedProbe<UIMenuItem*>(); },
                       [&] {
                           two->handleInputEvent(MouseButtonPressedEvent(EMouse::Left),
                                                 pointAt(5.0f, 5.0f));
                       }),
              kGreenOwners);
    // Press on a plain item reports through the action slot.
    probe.rewire = [&] { one->_onAction = nullptr; };
    EXPECT_EQ(runPhase(probe, [&] { one->_onAction = armedProbe<>(); },
                       [&] {
                           one->handleInputEvent(MouseButtonPressedEvent(EMouse::Left),
                                                 pointAt(5.0f, 5.0f));
                       }),
              kGreenOwners);

    // RED controls: direct member calls.
    probe.rewire = [&] { one->_onHovered = nullptr; };
    EXPECT_EQ(runPhase(probe, [&] { one->_onHovered = armedProbe<UIMenuItem*>(); },
                       [&] { one->_onHovered(one); }),
              kRedOwners);
    probe.rewire = [&] { one->_onAction = nullptr; };
    EXPECT_EQ(runPhase(probe, [&] { one->_onAction = armedProbe<>(); },
                       [&] { one->_onAction(); }),
              kRedOwners);
    EXPECT_EQ(probe.token.use_count(), 1);
}

TEST(HandlerSnapshotEvidenceTest, MenuActivateHighlightedHandlersSurviveTheirOwnRewire)
{
    auto menu = UIMenu::create({
        UIMenu::FItem{.label = "One"},
        UIMenu::FItem{.label = "Two"},
    });
    ASSERT_NE(menu, nullptr);
    ASSERT_EQ(menu->menuItems().size(), 2u);
    UIMenuItem* one = menu->menuItems()[0];
    UIMenuItem* two = menu->menuItems()[1];
    two->_bShowsSubmenu = true;

    FSelfRewireProbe probe;

    // Enter on a plain highlighted item -> action slot.
    probe.rewire = [&] { one->_onAction = nullptr; };
    EXPECT_EQ(runPhase(probe, [&] { one->_onAction = armedProbe<>(); },
                       [&] {
                           menu->setHighlight(0);
                           (void)menu->handleInputEvent(keyPress(EKey::Enter), pointAt(0.0f, 0.0f));
                       }),
              kGreenOwners);

    // Enter on a submenu item -> hover slot (opens the submenu).
    probe.rewire = [&] { two->_onHovered = nullptr; };
    EXPECT_EQ(runPhase(probe, [&] { two->_onHovered = armedProbe<UIMenuItem*>(); },
                       [&] {
                           menu->setHighlight(1);
                           (void)menu->handleInputEvent(keyPress(EKey::Enter), pointAt(0.0f, 0.0f));
                       }),
              kGreenOwners);

    // Right arrow on a submenu item -> hover slot.
    EXPECT_EQ(runPhase(probe, [&] { two->_onHovered = armedProbe<UIMenuItem*>(); },
                       [&] {
                           menu->setHighlight(1);
                           (void)menu->handleInputEvent(keyPress(EKey::Right), pointAt(0.0f, 0.0f));
                       }),
              kGreenOwners);

    probe.rewire = [&] { one->_onAction = nullptr; };
    EXPECT_EQ(runPhase(probe, [&] { one->_onAction = armedProbe<>(); },
                       [&] { one->_onAction(); }),
              kRedOwners);
    EXPECT_EQ(probe.token.use_count(), 1);
}

// ============================================================================
// Tab bar
// ============================================================================

namespace
{

struct FTabStripFixture
{
    explicit FTabStripFixture(bool bDragArmed = false)
    {
        bar->_bDraggableTabs = bDragArmed;
        first                = bar->addTab("First");
        second               = bar->addTab("Second");
        bar->_layoutRect     = Rect2D{.pos = {0.0f, 0.0f}, .extent = {300.0f, 30.0f}};
        first->_layoutRect   = Rect2D{.pos = {0.0f, 0.0f}, .extent = {100.0f, 30.0f}};
        second->_layoutRect  = Rect2D{.pos = {100.0f, 0.0f}, .extent = {100.0f, 30.0f}};
    }

    std::shared_ptr<UITabBar> bar    = std::make_shared<UITabBar>("Tabs");
    UITabButton*              first  = nullptr;
    UITabButton*              second = nullptr;
};

} // namespace

TEST(HandlerSnapshotEvidenceTest, TabBarButtonHandlersSurviveTheirOwnRewire)
{
    FTabStripFixture strip;
    FSelfRewireProbe probe;

    // Navigation (two call sites).
    probe.rewire = [&] { strip.first->_onNavigate = nullptr; };
    EXPECT_EQ(runPhase(probe, [&] { strip.first->_onNavigate = armedProbe<int>(); },
                       [&] {
                           strip.first->handleInputEvent(keyPress(EKey::Left), pointAt(0.0f, 0.0f));
                       }),
              kGreenOwners);
    EXPECT_EQ(runPhase(probe, [&] { strip.first->_onNavigate = armedProbe<int>(); },
                       [&] {
                           strip.first->handleInputEvent(keyPress(EKey::Right), pointAt(0.0f, 0.0f));
                       }),
              kGreenOwners);

    // Activation from the keyboard.
    probe.rewire = [&] { strip.first->_onActivated = nullptr; };
    EXPECT_EQ(runPhase(probe, [&] { strip.first->_onActivated = armedProbe<>(); },
                       [&] {
                           strip.first->handleInputEvent(keyPress(EKey::Enter), pointAt(0.0f, 0.0f));
                       }),
              kGreenOwners);
    // Activation from a plain press (no drag arming).
    EXPECT_EQ(runPhase(probe, [&] { strip.first->_onActivated = armedProbe<>(); },
                       [&] {
                           strip.first->handleInputEvent(MouseButtonPressedEvent(EMouse::Left),
                                                         pointAt(50.0f, 15.0f));
                       }),
              kGreenOwners);

    probe.rewire = [&] { strip.first->_onNavigate = nullptr; };
    EXPECT_EQ(runPhase(probe, [&] { strip.first->_onNavigate = armedProbe<int>(); },
                       [&] { strip.first->_onNavigate(-1); }),
              kRedOwners);
    probe.rewire = [&] { strip.first->_onActivated = nullptr; };
    EXPECT_EQ(runPhase(probe, [&] { strip.first->_onActivated = armedProbe<>(); },
                       [&] { strip.first->_onActivated(); }),
              kRedOwners);
    EXPECT_EQ(probe.token.use_count(), 1);
}

TEST(HandlerSnapshotEvidenceTest, TabBarReleaseActivationSurvivesItsOwnRewire)
{
    FTabStripFixture strip{/*bDragArmed=*/true};
    FSelfRewireProbe probe;
    probe.rewire = [&] { strip.first->_onActivated = nullptr; };

    // The drag-armed press arms the button; the release then activates it.
    EXPECT_EQ(runPhase(probe, [&] { strip.first->_onActivated = armedProbe<>(); },
                       [&] {
                           strip.first->handleInputEvent(MouseButtonPressedEvent(EMouse::Left),
                                                         pointAt(50.0f, 15.0f));
                           strip.first->handleInputEvent(MouseButtonReleasedEvent(EMouse::Left),
                                                         pointAt(50.0f, 15.0f));
                       }),
              kGreenOwners);
    EXPECT_EQ(runPhase(probe, [&] { strip.first->_onActivated = armedProbe<>(); },
                       [&] { strip.first->_onActivated(); }),
              kRedOwners);
    EXPECT_EQ(probe.token.use_count(), 1);
}

TEST(HandlerSnapshotEvidenceTest, TabBarCloseAndContextHandlersSurviveTheirOwnRewire)
{
    FTabStripFixture strip;
    FSelfRewireProbe probe;

    strip.first->_bClosable = true;
    const glm::vec2 closePoint = rectCenter(strip.first->closeHitRect());

    probe.rewire = [&] { strip.first->_onClose = nullptr; };
    EXPECT_EQ(runPhase(probe, [&] { strip.first->_onClose = armedProbe<>(); },
                       [&] {
                           strip.first->handleInputEvent(MouseButtonPressedEvent(EMouse::Left),
                                                         pointAt(closePoint.x, closePoint.y));
                       }),
              kGreenOwners);

    probe.rewire = [&] { strip.first->_onContextMenu = nullptr; };
    EXPECT_EQ(runPhase(probe, [&] { strip.first->_onContextMenu = armedProbe<const glm::vec2&>(); },
                       [&] {
                           strip.first->handleInputEvent(
                               MouseButtonPressedEvent(EMouse::Right), pointAt(50.0f, 15.0f));
                       }),
              kGreenOwners);

    probe.rewire = [&] { strip.first->_onClose = nullptr; };
    EXPECT_EQ(runPhase(probe, [&] { strip.first->_onClose = armedProbe<>(); },
                       [&] { strip.first->_onClose(); }),
              kRedOwners);
    EXPECT_EQ(probe.token.use_count(), 1);
}

TEST(HandlerSnapshotEvidenceTest, TabBarStripHandlersSurviveTheirOwnRewire)
{
    FTabStripFixture strip;
    FSelfRewireProbe probe;

    // Right click on the empty strip.
    probe.rewire = [&] { strip.bar->_onTabContextMenu = nullptr; };
    EXPECT_EQ(runPhase(probe,
                       [&] {
                           strip.bar->_onTabContextMenu =
                               armedProbe<int, const glm::vec2&>();
                       },
                       [&] {
                           (void)strip.bar->handleInputEvent(
                               MouseButtonPressedEvent(EMouse::Right), pointAt(250.0f, 15.0f));
                       }),
              kGreenOwners);

    // Double click on the empty strip.
    probe.rewire = [&] { strip.bar->_onStripDoubleClick = nullptr; };
    EXPECT_EQ(runPhase(probe, [&] { strip.bar->_onStripDoubleClick = armedProbe<>(); },
                       [&] {
                           MouseButtonPressedEvent press(EMouse::Left);
                           press._clickCount = 2;
                           (void)strip.bar->handleInputEvent(press, pointAt(250.0f, 15.0f));
                       }),
              kGreenOwners);

    probe.rewire = [&] { strip.bar->_onTabContextMenu = nullptr; };
    EXPECT_EQ(runPhase(probe,
                       [&] {
                           strip.bar->_onTabContextMenu =
                               armedProbe<int, const glm::vec2&>();
                       },
                       [&] { strip.bar->_onTabContextMenu(-1, glm::vec2{}); }),
              kRedOwners);
    EXPECT_EQ(probe.token.use_count(), 1);
}

TEST(HandlerSnapshotEvidenceTest, TabBarDragHandlersSurviveTheirOwnRewire)
{
    // The armed drag is entered from MouseMoved, and the button only accepts a
    // move that is inside its rect OR routed as a CAPTURED event (TabBar.cpp:
    // "!ctx.bViaCapture && !bPointInside" -> false). The capture itself needs a
    // live pointer session, which only WidgetTree::dispatchEvent records. This
    // test drives both halves at the seams the router uses - a direct press at a
    // point inside the tab (armed branch sets _bPressed) and a move carrying
    // bViaCapture (what the router sets for the captured widget) - so it does not
    // depend on router internals or on a layout pass.
    WidgetTree tree({.width = 400, .height = 300});
    FTabStripFixture strip{/*bDragArmed=*/true};
    (void)tree.attachToLayer(WidgetTree::ELayer::Content, strip.bar, slotAt(0.0f, 0.0f, 300.0f, 30.0f));

    // State dump attached to every assertion: a failure prints what the drag path
    // actually saw (geometry, gates, which slots are armed) instead of only naming
    // a token count.
    const auto dragState = [&](const UITabButton& tab)
    {
        return std::format("bar={} tab={} allowsArmed={} dragging={} armSlot={} beginSlot={}",
                           describeRect(strip.bar->getLayoutRect()),
                           describeRect(tab.getLayoutRect()),
                           strip.bar->allowsArmedTabDrag(tab),
                           tree.isDragging(),
                           static_cast<bool>(tab._onDragArmed),
                           static_cast<bool>(strip.bar->_onTabDragBegin));
    };

    // One drag-arm gesture at the router seams: a press inside the tab (the armed
    // branch records _bPressed) and a captured move that leaves the strip
    // (bViaCapture is what the router sets for the captured widget), so the arm
    // path runs instead of the reorder path.
    const auto pressAndCapturedMoveOn = [&](UITabButton& tab)
    {
        const glm::vec2 press = rectCenter(tab.getLayoutRect());
        const glm::vec2 move  = {press.x + 300.0f, press.y + 200.0f};
        ASSERT_FALSE(strip.bar->hitTestLayoutRect(move))
            << "move must leave the strip so the arm path (not reorder) runs; " << dragState(tab);
        ASSERT_TRUE(tab.handleInputEvent(MouseButtonPressedEvent(EMouse::Left), pointAt(press.x, press.y)))
            << "press at " << press.x << "," << press.y << " must be consumed by the tab; " << dragState(tab);
        ASSERT_TRUE(tab.handleInputEvent(MouseMoveEvent(move.x, move.y), captureAt(move.x, move.y)))
            << "the captured move must be consumed by the tab; " << dragState(tab);
    };

    ASSERT_GT(strip.first->getLayoutRect().extent.x, 0.0f) << dragState(*strip.first);
    ASSERT_FALSE(tree.isDragging())
        << "fixture must not start with an active drag session; " << dragState(*strip.first);

    FSelfRewireProbe probe;

    // Segment 1: the button's drag-arm slot.
    ASSERT_TRUE(strip.first->_onDragArmed)
        << "the bar installs the tab's arm callback at addTab(); " << dragState(*strip.first);
    ASSERT_TRUE(strip.bar->allowsArmedTabDrag(*strip.first))
        << "bar must allow arming this tab (draggable + canBeginTabDrag); " << dragState(*strip.first);
    probe.rewire = [&] { strip.first->_onDragArmed = nullptr; };
    EXPECT_EQ(runPhase(probe, [&] { strip.first->_onDragArmed = armedProbe<>(); },
                       [&] { pressAndCapturedMoveOn(*strip.first); }),
              kGreenOwners)
        << dragState(*strip.first);
    EXPECT_FALSE(strip.first->_onDragArmed)
        << "segment 1's rewire must leave the slot it drove empty; " << dragState(*strip.first);

    // Segment 2: the bar's drag-begin slot, reached through a tab's arm callback.
    //
    // Segment 1 installed its probe on `first->_onDragArmed` and that probe's own
    // rewire emptied the slot, so driving `first` again would stop the arm path at
    // `_onDragArmed()` and never reach the bar - `_onTabDragBegin` stays silent
    // (observed -1) and its armed closure is left installed, which is what made the
    // RED tail below read 2. addTab() is the bar's public seam that installs the
    // real arm callback, so this segment runs on a tab whose
    // button -> bar arm -> _onTabDragBegin chain is intact, while `first` keeps the
    // state the RED tail expects.
    UITabButton* third = strip.bar->addTab("Third");
    ASSERT_NE(third, nullptr) << dragState(*strip.first);
    third->_layoutRect = Rect2D{.pos = {200.0f, 0.0f}, .extent = {100.0f, 30.0f}};
    ASSERT_TRUE(third->_onDragArmed)
        << "addTab() must install the real arm callback on the new tab; " << dragState(*third);
    ASSERT_TRUE(strip.bar->allowsArmedTabDrag(*third))
        << "bar must allow arming the new tab; " << dragState(*third);

    probe.rewire = [&] { strip.bar->_onTabDragBegin = nullptr; };
    EXPECT_EQ(runPhase(probe,
                       [&] {
                           strip.bar->_onTabDragBegin =
                               armedProbe<int, const std::string&>();
                       },
                       [&] { pressAndCapturedMoveOn(*third); }),
              kGreenOwners)
        << dragState(*third);
    EXPECT_FALSE(strip.bar->_onTabDragBegin)
        << "segment 2's rewire must clear the slot it drove; " << dragState(*third);

    // RED control: the pre-fix shape, invoked directly on the button's arm slot.
    probe.rewire = [&] { strip.first->_onDragArmed = nullptr; };
    EXPECT_EQ(runPhase(probe, [&] { strip.first->_onDragArmed = armedProbe<>(); },
                       [&] { strip.first->_onDragArmed(); }),
              kRedOwners)
        << dragState(*strip.first);
    EXPECT_EQ(probe.token.use_count(), 1) << dragState(*strip.first);
}

TEST(HandlerSnapshotEvidenceTest, TabBarSelectedAndReorderedHandlersSurviveTheirOwnRewire)
{
    FTabStripFixture strip;
    FSelfRewireProbe probe;

    probe.rewire = [&] { strip.bar->_onTabSelected = nullptr; };
    EXPECT_EQ(runPhase(probe, [&] { strip.bar->_onTabSelected = armedProbe<int>(); },
                       [&] { strip.bar->selectTab(1); }),
              kGreenOwners);

    probe.rewire = [&] { strip.bar->_onTabReordered = nullptr; };
    EXPECT_EQ(runPhase(probe,
                       [&] { strip.bar->_onTabReordered = armedProbe<int, int>(); },
                       [&] {
                           strip.bar->reorderDraggedTab(*strip.bar->tabAt(0),
                                                        glm::vec2{150.0f, 15.0f});
                       }),
              kGreenOwners);

    probe.rewire = [&] { strip.bar->_onTabReordered = nullptr; };
    EXPECT_EQ(runPhase(probe,
                       [&] { strip.bar->_onTabReordered = armedProbe<int, int>(); },
                       [&] { strip.bar->_onTabReordered(0, 1); }),
              kRedOwners);
    EXPECT_EQ(probe.token.use_count(), 1);
}

// ============================================================================
// Table grid
// ============================================================================

TEST(HandlerSnapshotEvidenceTest, TableGridSelectionHandlerSurvivesItsOwnRewire)
{
    auto rows = std::make_shared<ReactiveList<UITableGrid::FTableRow>>();
    (void)rows->push(UITableGrid::FTableRow{.id = "r0", .cells = {"a"}});
    (void)rows->push(UITableGrid::FTableRow{.id = "r1", .cells = {"b"}});

    auto grid = std::make_shared<UITableGrid>("Grid");
    grid->bindData(rows);
    grid->_bHeaderRow = false;
    grid->_layoutRect = Rect2D{.pos = {0.0f, 0.0f}, .extent = {200.0f, 44.0f}};

    FSelfRewireProbe probe;
    probe.rewire = [&] { grid->_onSelectionChanged = nullptr; };
    EXPECT_EQ(runPhase(probe, [&] { grid->_onSelectionChanged = armedProbe<int>(); },
                       [&] {
                           grid->handleInputEvent(MouseButtonPressedEvent(EMouse::Left),
                                                  pointAt(10.0f, 10.0f));
                       }),
              kGreenOwners);
    EXPECT_EQ(runPhase(probe, [&] { grid->_onSelectionChanged = armedProbe<int>(); },
                       [&] { grid->_onSelectionChanged(0); }),
              kRedOwners);
    EXPECT_EQ(probe.token.use_count(), 1);
}

// ============================================================================
// Tree view
// ============================================================================

TEST(HandlerSnapshotEvidenceTest, TreeViewSelectionHandlersSurviveTheirOwnRewire)
{
    auto roots = std::make_shared<ReactiveList<UITreeView::FNode>>();
    (void)roots->push(UITreeView::FNode{.id = "n0", .label = "n0"});
    (void)roots->push(UITreeView::FNode{.id = "n1", .label = "n1"});

    auto view = std::make_shared<UITreeView>("Tree");
    view->bindData(roots);
    view->_layoutRect = Rect2D{.pos = {0.0f, 0.0f}, .extent = {200.0f, 48.0f}};

    FSelfRewireProbe probe;
    probe.rewire = [&] { view->_onSelectionChanged = nullptr; };

    // Left press (selection site).
    EXPECT_EQ(runPhase(probe, [&] { view->_onSelectionChanged = armedProbe<const std::string&>(); },
                       [&] {
                           view->handleInputEvent(MouseButtonPressedEvent(EMouse::Left),
                                                  pointAt(10.0f, 10.0f));
                       }),
              kGreenOwners);
    // Right press (selection site; the context menu then runs separately).
    EXPECT_EQ(runPhase(probe, [&] { view->_onSelectionChanged = armedProbe<const std::string&>(); },
                       [&] {
                           view->handleInputEvent(MouseButtonPressedEvent(EMouse::Right),
                                                  pointAt(10.0f, 10.0f));
                       }),
              kGreenOwners);

    // Right press (context-menu site).
    probe.rewire = [&] { view->_onContextMenu = nullptr; };
    EXPECT_EQ(runPhase(probe,
                       [&] {
                           view->_onContextMenu =
                               armedProbe<const std::string&, const glm::vec2&>();
                       },
                       [&] {
                           view->handleInputEvent(MouseButtonPressedEvent(EMouse::Right),
                                                  pointAt(10.0f, 10.0f));
                       }),
              kGreenOwners);

    probe.rewire = [&] { view->_onSelectionChanged = nullptr; };
    EXPECT_EQ(runPhase(probe, [&] { view->_onSelectionChanged = armedProbe<const std::string&>(); },
                       [&] { view->_onSelectionChanged(std::string{"n0"}); }),
              kRedOwners);
    EXPECT_EQ(probe.token.use_count(), 1);
}

TEST(HandlerSnapshotEvidenceTest, TreeViewToggleExpandedHandlerSurvivesItsOwnRewire)
{
    auto roots = std::make_shared<ReactiveList<UITreeView::FNode>>();
    (void)roots->push(UITreeView::FNode{.id = "n0", .label = "n0"});
    auto view = std::make_shared<UITreeView>("Tree");
    view->bindData(roots);

    FSelfRewireProbe probe;
    probe.rewire = [&] { view->_onToggleExpanded = nullptr; };
    EXPECT_EQ(runPhase(probe,
                       [&] {
                           view->_onToggleExpanded =
                               armedProbe<const std::string&, bool>();
                       },
                       [&] { view->toggleExpanded("n0"); }),
              kGreenOwners);
    EXPECT_EQ(runPhase(probe,
                       [&] {
                           view->_onToggleExpanded =
                               armedProbe<const std::string&, bool>();
                       },
                       [&] { view->_onToggleExpanded(std::string{"n0"}, true); }),
              kRedOwners);
    EXPECT_EQ(probe.token.use_count(), 1);
}

TEST(HandlerSnapshotEvidenceTest, TreeViewRowToggleHandlerSurvivesItsOwnRewire)
{
    auto roots = std::make_shared<ReactiveList<UITreeView::FNode>>();
    (void)roots->push(UITreeView::FNode{.id = "n0", .label = "n0"});
    auto view = std::make_shared<UITreeView>("Tree");
    view->bindData(roots);
    view->_layoutRect = Rect2D{.pos = {0.0f, 0.0f}, .extent = {200.0f, 48.0f}};

    FSelfRewireProbe probe;
    probe.rewire = [&] { view->setRowToggleSpec({}); };

    // Arm through the setter, then drop the test's own spec copy so only the
    // widget's copy holds the probe.
    const auto armToggle = [&] {
        FRowToggleSpec spec;
        spec.bEnabled  = true;
        spec.onToggled = armedProbe<const std::string&>();
        view->setRowToggleSpec(std::move(spec));
    };

    // Press inside the trailing toggle band (row 0, band at the right edge).
    EXPECT_EQ(runPhase(probe, armToggle,
                       [&] {
                           view->handleInputEvent(MouseButtonPressedEvent(EMouse::Left),
                                                  pointAt(190.0f, 10.0f));
                       }),
              kGreenOwners);
    EXPECT_EQ(runPhase(probe, armToggle,
                       [&] { view->rowToggle().onToggled(std::string{"n0"}); }),
              kRedOwners);
    EXPECT_EQ(probe.token.use_count(), 1);
}

TEST(HandlerSnapshotEvidenceTest, TreeViewReorderHandlerSurvivesItsOwnRewire)
{
    WidgetTree tree({.width = 400, .height = 300});
    auto       roots = std::make_shared<ReactiveList<UITreeView::FNode>>();
    (void)roots->push(UITreeView::FNode{.id = "n0", .label = "n0"});
    (void)roots->push(UITreeView::FNode{.id = "n1", .label = "n1"});
    auto view = std::make_shared<UITreeView>("Tree");
    (void)tree.attachToLayer(WidgetTree::ELayer::Content, view, slotAt(0.0f, 0.0f, 200.0f, 48.0f));
    view->bindData(roots);
    view->setReorderable(true);
    view->_layoutRect = Rect2D{.pos = {0.0f, 0.0f}, .extent = {200.0f, 48.0f}};

    FSelfRewireProbe probe;
    probe.rewire = [&] { view->_onReorder = nullptr; };
    EXPECT_EQ(runPhase(probe,
                       [&] {
                           view->_onReorder =
                               armedProbe<const std::string&, const std::string&, int>();
                       },
                       [&] {
                           const auto operation = FTreeReorderDragDropOp::make("n0", "n0");
                           (void)tree.dropExternal(*operation, glm::vec2{10.0f, 30.0f});
                       }),
              kGreenOwners);
    EXPECT_EQ(runPhase(probe,
                       [&] {
                           view->_onReorder =
                               armedProbe<const std::string&, const std::string&, int>();
                       },
                       [&] {
                           view->_onReorder(std::string{"n0"}, std::string{"n1"}, 0);
                       }),
              kRedOwners);
    EXPECT_EQ(probe.token.use_count(), 1);
}

// ============================================================================
// Split pane
// ============================================================================

TEST(HandlerSnapshotEvidenceTest, SplitPaneRatioHandlerSurvivesItsOwnRewire)
{
    WidgetTree tree({.width = 400, .height = 300});
    auto       pane = std::make_shared<UISplitPane>("Split");
    (void)tree.attachToLayer(WidgetTree::ELayer::Content, pane, slotAt(20.0f, 20.0f, 200.0f, 100.0f));
    pane->addChild(std::make_shared<UIContainer>("Left"));
    pane->addChild(std::make_shared<UIContainer>("Right"));
    tree.layout();

    const Rect2D    divider = pane->getDividerRect();
    ASSERT_GT(divider.extent.x * divider.extent.y, 0.0f) << "split divider must be arranged";
    const glm::vec2 dividerPoint = rectCenter(divider);

    FSelfRewireProbe probe;
    probe.rewire = [&] { pane->setSplitRatioChangedCallback(nullptr); };
    EXPECT_EQ(runPhase(probe,
                       [&] { pane->setSplitRatioChangedCallback(armedProbe<float>()); },
                       [&] {
                           // Two presses on the divider are the reset-to-half gesture.
                           (void)pane->handleInputEvent(MouseButtonPressedEvent(EMouse::Left),
                                                        pointAt(dividerPoint.x, dividerPoint.y));
                           (void)pane->handleInputEvent(MouseButtonPressedEvent(EMouse::Left),
                                                        pointAt(dividerPoint.x, dividerPoint.y));
                       }),
              kGreenOwners);
    EXPECT_EQ(runPhase(probe,
                       [&] { pane->setSplitRatioChangedCallback(armedProbe<float>()); },
                       [&] { pane->splitRatioChangedCallback()(0.5f); }),
              kRedOwners);
    EXPECT_EQ(probe.token.use_count(), 1);
}

TEST(HandlerSnapshotEvidenceTest, SearchComboBoxSelectionHandlerSurvivesItsOwnRewire)
{
    // The selection is delivered from a popup menu item, so the combo's slot is
    // invoked from the popup layer's route while the combo itself owns the menu.
    WidgetTree tree({.width = 400, .height = 300});
    auto       combo = std::make_shared<UISearchComboBox>("Search");
    (void)tree.attachToLayer(WidgetTree::ELayer::Content, combo, slotAt(0.0f, 0.0f, 160.0f, 24.0f));
    combo->_items     = {"alpha", "beta"};
    combo->_layoutRect = Rect2D{.pos = {0.0f, 0.0f}, .extent = {160.0f, 24.0f}};

    const auto openFilteredMenu = [&]() -> UIMenu*
    {
        combo->onFocusGained(false);
        (void)combo->handleInputEvent(KeyTypedEvent("a"), pointAt(10.0f, 10.0f));
        UICanvasRoot* layer = tree.getLayer(WidgetTree::ELayer::Popup);
        if (!layer)
        {
            return nullptr;
        }
        for (const auto& child : layer->getChildren())
        {
            if (auto* menu = dynamic_cast<UIMenu*>(child.get()))
            {
                return menu;
            }
        }
        return nullptr;
    };

    FSelfRewireProbe probe;
    probe.rewire = [&] { combo->_onSelectionChanged = nullptr; };

    EXPECT_EQ(runPhase(probe,
                       [&] { combo->_onSelectionChanged = armedProbe<int>(); },
                       [&] {
                           UIMenu* menu = openFilteredMenu();
                           ASSERT_NE(menu, nullptr) << "typed filter must open the popup menu";
                           auto items = menu->menuItems();
                           ASSERT_FALSE(items.empty());
                           (void)items.front()->handleInputEvent(
                               MouseButtonPressedEvent(EMouse::Left), captureAt(1.0f, 1.0f));
                       }),
              kGreenOwners);
    EXPECT_EQ(runPhase(probe, [&] { combo->_onSelectionChanged = armedProbe<int>(); },
                       [&] { combo->_onSelectionChanged(0); }),
              kRedOwners);
    EXPECT_EQ(probe.token.use_count(), 1);
}

TEST(HandlerSnapshotEvidenceTest, DockFloatingWindowActivatedHandlerSurvivesItsOwnRewire)
{
    // The activation slot fires from the title-strip drag: press in the header,
    // then move past the 6px arming threshold.
    registerSyntheticFont(13);
    WidgetTree tree({.width = 800, .height = 600});
    auto       window = std::make_shared<UIDockFloatingWindow>("Floating", kInvalidFloatingWindowId, nullptr);
    (void)tree.attachToLayer(WidgetTree::ELayer::Content, window, slotAt(120.0f, 120.0f, 360.0f, 260.0f));
    tree.layout();

    // The header is an implementation detail; the title strip is the child named
    // "<window>_Header" that the press path checks against its own layout rect.
    const std::function<UIElement*(UIElement&)> findHeader = [&](UIElement& node) -> UIElement*
    {
        if (node._name == "Floating_Header")
        {
            return &node;
        }
        for (const auto& child : node.getChildren())
        {
            if (UIElement* found = findHeader(*child))
            {
                return found;
            }
        }
        return nullptr;
    };
    UIElement* header = findHeader(*window);
    ASSERT_NE(header, nullptr) << "floating window must build its title header";
    ASSERT_GT(header->_layoutRect.extent.y, 0.0f) << "title header must be arranged";
    const glm::vec2 pressPoint = rectCenter(header->_layoutRect);
    const glm::vec2 movePoint  = {pressPoint.x + 10.0f, pressPoint.y};

    FSelfRewireProbe probe;
    probe.rewire = [&] { window->_onActivated = nullptr; };
    EXPECT_EQ(runPhase(probe, [&] { window->_onActivated = armedProbe<>(); },
                       [&] {
                           (void)window->handleInputEvent(MouseButtonPressedEvent(EMouse::Left),
                                                          pointAt(pressPoint.x, pressPoint.y));
                           (void)window->handleInputEvent(MouseMoveEvent(movePoint.x, movePoint.y),
                                                          pointAt(movePoint.x, movePoint.y));
                       }),
              kGreenOwners)
        << "title drag must keep the running activation closure alive";
    EXPECT_EQ(runPhase(probe, [&] { window->_onActivated = armedProbe<>(); },
                       [&] { window->_onActivated(); }),
              kRedOwners);
    EXPECT_EQ(probe.token.use_count(), 1);
}

} // namespace ya
