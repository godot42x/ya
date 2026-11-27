#include "GameEditor/UI/Tabs/EditorPlayToolbarTab.h"

#include "GUI/Binding/ActionMap.h"
#include "GUI/Declarative/Build.h"
#include "GUI/Layout/UILayout.h"
#include "GUI/Widgets/Controls/Button.h"
#include "GUI/Widgets/Controls/Container.h"
#include "GameEditor/EditorLayer.h"
#include "GameEditor/EditorModule.h"
#include "GameEditor/UI/Shell/EditorListRows.h"
#include "GameEditor/Localization/EditorLocalization.h"
#include "GUI/Tooling/EditorTheme.h"
#include "GameRuntime/App.h"

namespace ya
{

EditorPlayToolbarTab::EditorPlayToolbarTab(std::weak_ptr<ActionMap> actions, App* app)
    : UICompoundWidget("PlayToolbarBody", "panel.canvas")
    , _actions(std::move(actions))
    , _app(app)
{
    enableTick();
}

void EditorPlayToolbarTab::construct()
{
    // Transport is an action id, not a callback: the button asks the owner
    // root's table at click time. Losing the table is losing the window that
    // owned the command, so the click does nothing.
    auto execute = [this](const char* id) {
        if (const std::shared_ptr<ActionMap> actions = _actions.lock()) {
            (void)actions->execute(id);
        }
    };
    auto play = iconLabeledButton("PlayToolbarPlay", "Play", editor_icons::kPlay).setOnClick(
        [execute]() { execute("runtime.play"); });
    auto simulate =
        iconLabeledButton("PlayToolbarSimulate", "Simulate", editor_icons::kSimulate).setOnClick(
            [execute]() { execute("runtime.simulate"); });
    auto stop = iconLabeledButton("PlayToolbarStop", "Stop", editor_icons::kStop).setOnClick(
        [execute]() { execute("runtime.stop"); });
    auto detach = labeledButton("PlayToolbarDetach", "editor.play.detach", "Detach").setOnClick([this]() {
        EditorLayer* layer = getEditorLayer();
        if (!layer || !_app) {
            return;
        }
        if (!_app->isRuntimeMode() && !_app->isSimulationMode()) {
            return;
        }
        layer->setRuntimeInputDetached(!layer->isRuntimeInputDetached());
    });

    _playButton     = play.share();
    _simulateButton = simulate.share();
    _stopButton     = stop.share();
    _detachButton   = detach.share();

    // The compound's content slot centers the hug-content row; the buttons
    // read as a mode group, the active one highlighted (see refresh).
    addDetachedChild(ui::row("PlayToolbarRow")
                         .setSpacing(6.0f)
                         .setPadding({6.0f, 2.0f})
                         .child(_playButton, ui::boxSlot().preferredSize({76.0f, 26.0f}))
                         .child(_simulateButton, ui::boxSlot().preferredSize({96.0f, 26.0f}))
                         .child(_stopButton, ui::boxSlot().preferredSize({76.0f, 26.0f}))
                         .child(_detachButton, ui::boxSlot().preferredSize({76.0f, 26.0f}))
                         .release(),
                     [](UIElement&, UISlot& slot) {
                         if (auto* content = slot.as<UIContentSlot>()) {
                             content->setHAlign(EUIOverlayAlignment::Center);
                             content->setVAlign(EUIOverlayAlignment::Center);
                         }
                     });
}

void EditorPlayToolbarTab::onAttached()
{
    refresh();
}

void EditorPlayToolbarTab::onSpawnComplete()
{
    refresh();
}

void EditorPlayToolbarTab::tick(float)
{
    refresh();
}

void EditorPlayToolbarTab::refresh()
{
    if (!_app) {
        return;
    }
    // The mode buttons read as a radio group: the active mode's button is
    // highlighted (selectedFill) and stays enabled — re-clicking it is a
    // guarded no-op in startRuntime / startSimulation.
    const bool bPlaying    = _app->isRuntimeMode();
    const bool bSimulating = _app->isSimulationMode();
    if (_playButton) {
        _playButton->setSelected(bPlaying);
    }
    if (_simulateButton) {
        _simulateButton->setSelected(bSimulating);
    }
    const bool bRunning = bPlaying || bSimulating;
    if (_stopButton) {
        _stopButton->setEnabled(bRunning);
    }
    if (_detachButton) {
        const EditorLayer* layer = getEditorLayer();
        _detachButton->setEnabled(bRunning);
        _detachButton->setSelected(bRunning && layer && layer->isRuntimeInputDetached());
    }
}

} // namespace ya
