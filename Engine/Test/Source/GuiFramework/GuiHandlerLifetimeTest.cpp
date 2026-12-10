// A control callback may rewire or clear the member it is reached through while
// it runs. The call site must copy the callback (and the payload it is about to
// deliver) first, so the executing closure stays alive and the handler sees the
// value of THIS edit instead of whatever the widget holds afterwards.

#include "Core/Event.h"

#include "GUI/Widgets/WidgetTree.h"
#include "GUI/Widgets/Controls/Button.h"
#include "GUI/Widgets/Controls/CheckBox.h"
#include "GUI/Widgets/Controls/Dialog.h"
#include "GUI/Widgets/Controls/DragFloat.h"
#include "GUI/Widgets/Controls/Slider.h"
#include "GUI/Widgets/Controls/TextField.h"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <memory>
#include <string>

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

KeyPressedEvent keyPress(EKey::T key)
{
    KeyPressedEvent event;
    event._keyCode = key;
    return event;
}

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

TEST(GuiHandlerLifetimeTest, HandlerMayReplaceItselfWhileItRuns)
{
    WidgetTree tree({.width = 320, .height = 200});
    auto       toggle = std::make_shared<UICheckBox>("Toggle");
    (void)tree.attachToLayer(WidgetTree::ELayer::Content, toggle, slotAt(10.0f, 10.0f, 120.0f, 24.0f));

    struct FProbe
    {
        int  calls                   = 0;
        int  replacementCalls        = 0;
        int  liveCapturesAfterRewire = -1;
        bool bLastValue              = false;
        bool bReachedBodyEnd         = false;
    };

    FProbe probe;
    int    liveTags = 0;

    UICheckBox* const toggleRaw = toggle.get();
    toggle->_onChanged = [&, toggleRaw, tag = FLifetimeTag(&liveTags)](bool bChecked)
    {
        probe.calls      += 1;
        probe.bLastValue  = bChecked;
        (void)tag.padding[0];

        // Rewire the very member this call was reached through: the assignment
        // destroys the closure the member held, which is the closure that is
        // executing when the call site reads the member directly.
        toggleRaw->_onChanged = [&probe](bool) { probe.replacementCalls += 1; };

        probe.liveCapturesAfterRewire = liveTags;
        probe.bReachedBodyEnd         = true;
    };

    tree.setFocus(toggle.get());
    ASSERT_EQ(tree.dispatchEvent(keyPress(EKey::Space), pointAt(0.0f, 0.0f)),
              EWidgetRouteResult::HandledExclusive);

    EXPECT_EQ(probe.calls, 1);
    EXPECT_TRUE(probe.bLastValue);
    EXPECT_TRUE(probe.bReachedBodyEnd);
    EXPECT_GE(probe.liveCapturesAfterRewire, 1) << "the executing closure was destroyed by its own rewire";
    EXPECT_EQ(liveTags, 0) << "every copy of the old closure must be gone once the call returns";

    ASSERT_EQ(tree.dispatchEvent(keyPress(EKey::Space), pointAt(0.0f, 0.0f)),
              EWidgetRouteResult::HandledExclusive);
    EXPECT_EQ(probe.replacementCalls, 1);
    EXPECT_EQ(probe.calls, 1);
}

TEST(GuiHandlerLifetimeTest, ValueHandlersMayRewireThemselvesWhileTheyRun)
{
    WidgetTree tree({.width = 320, .height = 200});
    auto       drag   = std::make_shared<UIDragFloat>("Drag");
    auto       slider = std::make_shared<UISlider>("Slider");
    (void)tree.attachToLayer(WidgetTree::ELayer::Content, drag, slotAt(10.0f, 10.0f, 160.0f, 24.0f));
    (void)tree.attachToLayer(WidgetTree::ELayer::Content, slider, slotAt(10.0f, 50.0f, 160.0f, 24.0f));

    int   liveTags       = 0;
    int   dragCalls      = 0;
    int   dragRewire     = 0;
    int   dragLiveInBody = -1;
    float dragSeen       = -1.0f;
    int   sliderCalls    = 0;
    int   sliderLive     = -1;
    float sliderSeen     = -1.0f;

    UIDragFloat* const dragRaw = drag.get();
    drag->_onValueChanged      = [&, dragRaw, tag = FLifetimeTag(&liveTags)](float value)
    {
        ++dragCalls;
        dragSeen = value;
        (void)tag.padding[0];
        dragRaw->_onValueChanged = [&](float) { ++dragRewire; };
        dragRaw->setValue(0.9f, false);
        dragLiveInBody = liveTags;
    };
    drag->setValue(0.5f);

    EXPECT_EQ(dragCalls, 1);
    EXPECT_FLOAT_EQ(dragSeen, 0.5f) << "the handler must see the value of THIS edit";
    EXPECT_FLOAT_EQ(drag->_value, 0.9f) << "the handler write-back owns the field afterwards";
    EXPECT_EQ(dragRewire, 0);
    EXPECT_GE(dragLiveInBody, 1) << "the executing closure was destroyed by its own rewire";

    UISlider* const sliderRaw = slider.get();
    slider->_onValueChanged   = [&, sliderRaw, tag = FLifetimeTag(&liveTags)](float value)
    {
        ++sliderCalls;
        sliderSeen = value;
        (void)tag.padding[0];
        sliderRaw->_onValueChanged = nullptr;
        sliderLive                 = liveTags;
    };
    slider->setValue(0.25f);

    EXPECT_EQ(sliderCalls, 1);
    EXPECT_FLOAT_EQ(sliderSeen, 0.25f);
    EXPECT_GE(sliderLive, 1);
    EXPECT_FALSE(slider->_onValueChanged);
    EXPECT_EQ(liveTags, 0) << "every copy of the old closures must be gone once the calls return";
}

TEST(GuiHandlerLifetimeTest, TextFieldNotifiesThePayloadOfThisEdit)
{
    WidgetTree tree({.width = 320, .height = 200});
    auto       field = std::make_shared<UITextField>("Field");
    auto       other = std::make_shared<UIButton>("Other");
    (void)tree.attachToLayer(WidgetTree::ELayer::Content, field, slotAt(10.0f, 10.0f, 200.0f, 24.0f));
    (void)tree.attachToLayer(WidgetTree::ELayer::Content, other, slotAt(10.0f, 50.0f, 80.0f, 24.0f));

    std::string changed;
    std::string committed;
    int         changedCalls = 0;
    int         commitCalls  = 0;

    UITextField* const fieldRaw = field.get();
    field->_onTextChanged       = [&, fieldRaw](const std::string& text)
    {
        ++changedCalls;
        changed = text;
        fieldRaw->setText(std::string{});
        fieldRaw->_onTextChanged = [](const std::string&) {};
    };
    field->_onCommit = [&, fieldRaw](const std::string& text)
    {
        ++commitCalls;
        committed = text;
        fieldRaw->_onCommit = [](const std::string&) {};
        fieldRaw->setText(std::string{});
    };

    tree.setFocus(field.get());
    ASSERT_EQ(tree.dispatchEvent(KeyTypedEvent("hi"), pointAt(0.0f, 0.0f)),
              EWidgetRouteResult::HandledExclusive);
    EXPECT_EQ(changedCalls, 1);
    EXPECT_EQ(changed, "hi");
    EXPECT_TRUE(field->getText().empty());

    field->setText("bye");
    ASSERT_EQ(tree.dispatchEvent(keyPress(EKey::Enter), pointAt(0.0f, 0.0f)),
              EWidgetRouteResult::HandledExclusive);
    EXPECT_EQ(commitCalls, 1);
    EXPECT_EQ(committed, "bye");
    EXPECT_TRUE(field->getText().empty());
}

TEST(GuiHandlerLifetimeTest, DialogClosedHandlerMayRewireItselfAndFiresOnce)
{
    WidgetTree tree({.width = 480, .height = 320});
    auto       dialog = UIDialog::create("Confirm", nullptr);
    ASSERT_TRUE(dialog != nullptr);
    dialog->open(tree);
    ASSERT_TRUE(dialog->isAttached());

    int  liveTags         = 0;
    int  calls            = 0;
    int  replacementCalls = 0;
    int  liveInBody       = -1;
    bool bConfirmed       = true;
    bool bBodyReached     = false;

    UIDialog* const dialogRaw = dialog.get();
    dialog->_onClosed         = [&, dialogRaw, tag = FLifetimeTag(&liveTags)](bool confirmed)
    {
        ++calls;
        bConfirmed = confirmed;
        dialogRaw->_onClosed = [&replacementCalls](bool) { ++replacementCalls; };
        (void)tag.padding[0];
        liveInBody   = liveTags;
        bBodyReached = true;
    };

    ASSERT_EQ(tree.dispatchEvent(keyPress(EKey::Escape), pointAt(-1.0f, -1.0f)),
              EWidgetRouteResult::HandledExclusive);

    EXPECT_EQ(calls, 1);
    EXPECT_FALSE(bConfirmed);
    EXPECT_TRUE(bBodyReached);
    EXPECT_GE(liveInBody, 1) << "the executing dialog handler was destroyed by its own rewire";
    EXPECT_FALSE(dialog->isAttached());

    dialog->close();
    EXPECT_EQ(calls, 1);
    EXPECT_EQ(replacementCalls, 0);
    EXPECT_EQ(liveTags, 0);

    dialog->_onClosed = nullptr;
}

TEST(GuiHandlerLifetimeTest, DialogEscReportsOncePerOpenWithThatOpensHandler)
{
    WidgetTree tree({.width = 480, .height = 320});
    auto       dialog = UIDialog::create("Confirm", nullptr);

    int  firstCalls       = 0;
    int  secondCalls      = 0;
    bool bFirstConfirmed  = true;
    bool bSecondConfirmed = true;

    dialog->_onClosed = [&](bool bConfirmed)
    {
        ++firstCalls;
        bFirstConfirmed = bConfirmed;
    };
    dialog->open(tree);
    ASSERT_TRUE(dialog->isAttached());
    ASSERT_EQ(tree.dispatchEvent(keyPress(EKey::Escape), pointAt(-1.0f, -1.0f)),
              EWidgetRouteResult::HandledExclusive);

    EXPECT_EQ(firstCalls, 1);
    EXPECT_FALSE(bFirstConfirmed);
    EXPECT_FALSE(dialog->isAttached());

    // Reuse the same instance: the second open arms its own dismissal, and only the
    // handler set for that open may run (close() consumed the first one).
    dialog->_onClosed = [&](bool bConfirmed)
    {
        ++secondCalls;
        bSecondConfirmed = bConfirmed;
    };
    dialog->open(tree);
    ASSERT_TRUE(dialog->isAttached());
    ASSERT_EQ(tree.dispatchEvent(keyPress(EKey::Escape), pointAt(-1.0f, -1.0f)),
              EWidgetRouteResult::HandledExclusive);

    EXPECT_EQ(secondCalls, 1);
    EXPECT_EQ(firstCalls, 1) << "the first open's handler must not run again";
    EXPECT_FALSE(bSecondConfirmed);

    // Closing an already dismissed dialog reports nothing (no stale handler).
    dialog->close();
    EXPECT_EQ(firstCalls, 1);
    EXPECT_EQ(secondCalls, 1);
}

} // namespace ya
