#include "GameEditor/UI/Tabs/EditorSequenceTab.h"

#include "Core/System/VirtualFileSystem.h"
#include "GUI/Declarative/Build.h"
#include "GUI/Layout/UILayout.h"
#include "GUI/Tooling/EditorTheme.h"
#include "GUI/Widgets/Controls/Button.h"
#include "GUI/Widgets/Controls/CheckBox.h"
#include "GUI/Widgets/Controls/Container.h"
#include "GUI/Widgets/Controls/Slider.h"
#include "GUI/Widgets/Controls/Text.h"
#include "GameEditor/EditorLayer.h"
#include "GameEditor/UI/Shell/EditorListRows.h"
#include "GameRuntime/App.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <format>

namespace ya
{

EditorSequenceTab::EditorSequenceTab(EditorLayer& layer, App* app)
    : UICompoundWidget("SequenceBody", "panel.canvas")
    , _layer(&layer)
    , _app(app)
    , _providerId(reinterpret_cast<uint64_t>(this))
{
    // Which scene playback may write to is decided here, once: in play mode it
    // is the session's cloned scene (the active scene), and outside it only
    // when the user turned Preview on. A null resolver result means no write.
    _player.setSceneResolver([this]() -> Scene* {
        if (!isPlayMode() && !_bPreview) {
            return nullptr;
        }
        return _layer->getViewportInteractionScene();
    });
    enableTick();
}

void EditorSequenceTab::construct()
{
    _nameText = ui::text("SequenceName")
                    .setText("(no sequence)")
                    .setStyleKey("text.header")
                    .setVAlign(EWidgetAlignV::Center)
                    .share();
    _pathText = ui::text("SequencePath").setText("").setStyleKey("text.small").setWrap(true).share();
    _errorText = ui::text("SequenceError").setText("").setStyleKey("text.small").setWrap(true).share();

    _playButton = labeledButton("SequencePlay", "editor.sequence.play", "Play")
                      .setOnClick([this]() {
                          if (!_player.isLoaded()) {
                              return;
                          }
                          // A finished one-shot is a replay, not a no-op: the
                          // button's promise is "see it move".
                          if (!_player.isLoopEnabled() && _player.frameCount() > 0 &&
                              _player.currentFrame() >= _player.frameCount()) {
                              (void)_player.setFrame(0);
                          }
                          _player.play();
                      })
                      .share();
    _pauseButton = labeledButton("SequencePause", "editor.sequence.pause", "Pause")
                       .setOnClick([this]() { _player.pause(); })
                       .share();
    _stopButton = labeledButton("SequenceStop", "editor.sequence.stop", "Stop")
                      .setOnClick([this]() {
                          if (!_player.isLoaded()) {
                              return;
                          }
                          markPreviewWrite(_player.stop());
                          refresh();
                      })
                      .share();

    _loopBox = ui::checkBox("SequenceLoop")
                   .setText("Loop")
                   .setOnChanged([this](bool checked) { _player.setLoop(checked); })
                   .share();
    _previewBox = ui::checkBox("SequencePreview")
                      .setText("Preview")
                      .setChecked(false)
                      .setOnChanged([this](bool checked) { _bPreview = checked; })
                      .share();
    _followViewportBox = ui::checkBox("SequenceFollowViewport")
                             .setText("Viewport follows sequence camera")
                             .setChecked(true)
                             .setOnChanged([this](bool checked) { _player.setFollowViewport(checked); })
                             .share();

    _frameSlider = ui::slider("SequenceFrame")
                       .setValue(0.0f)
                       .setOnValueChanged([this](float value) {
                           if (_bSyncingSlider || !_player.isLoaded() || _player.frameCount() == 0) {
                               return;
                           }
                           _player.pause();
                           const auto frame = static_cast<uint64_t>(
                               std::llround(static_cast<double>(value) * static_cast<double>(_player.frameCount())));
                           markPreviewWrite(_player.setFrame(frame));
                       })
                       .share();

    _frameText = ui::text("SequenceFrameText").setText("Frame 0 / 0").setStyleKey("text.small").share();
    _timeText  = ui::text("SequenceTimeText")
                    .setText("0.00 s / 0.00 s  30 fps")
                    .setStyleKey("text.small")
                    .setHAlign(EWidgetAlignH::Right)
                    .share();

    auto header = ui::row("SequenceHeader").setSpacing(editor_density::kControlSpacing).child(_nameText).release();

    // Two rows, not one: this panel is a bottom dock tab and is often ~220 px
    // wide, where transport plus both switches on one row clips the switches.
    auto transport = ui::row("SequenceTransport")
                         .setSpacing(editor_density::kControlSpacing)
                         .child(_playButton, ui::boxSlot().preferredSize({60.0f, editor_density::kToolbarHeight}))
                         .child(_pauseButton, ui::boxSlot().preferredSize({60.0f, editor_density::kToolbarHeight}))
                         .child(_stopButton, ui::boxSlot().preferredSize({60.0f, editor_density::kToolbarHeight}))
                         .release();

    auto options = ui::row("SequenceOptions")
                       .setSpacing(editor_density::kControlSpacing)
                       .child(_loopBox)
                       .child(_previewBox)
                       .child(_followViewportBox)
                       .release();

    auto scrub = ui::row("SequenceScrub")
                     .setSpacing(editor_density::kControlSpacing)
                     .child(ui::text("SequenceFrameLabel")
                                .setText("Frame")
                                .setStyleKey("text.small")
                                .setVAlign(EWidgetAlignV::Center))
                     .child(_frameSlider, ui::boxSlot().fillWidth())
                     .release();

    auto readouts = ui::row("SequenceReadouts")
                        .setSpacing(editor_density::kControlSpacing)
                        .child(_frameText)
                        .child(_timeText, ui::boxSlot().fillWidth())
                        .release();

    auto root = ui::column("SequenceRoot")
                    .setSpacing(editor_density::kControlSpacing)
                    .setPadding({6.0f, 6.0f})
                    .child(header)
                    .child(_pathText)
                    .child(transport)
                    .child(options)
                    .child(scrub, ui::boxSlot().preferredSize({0.0f, editor_density::kToolbarHeight}))
                    .child(readouts)
                    .child(_errorText)
                    .release();
    addDetachedChild(root);
}

void EditorSequenceTab::onAttached()
{
    applyPendingOpen();
    // The viewport asks this provider every frame. It answers null whenever the
    // document is not playing or the follow switch is off, which is what keeps
    // the FreeCamera in charge without any state to restore.
    if (_layer != nullptr) {
        _layer->setSequenceCameraProvider(_providerId, [this](Scene& scene) { return viewportSequenceCamera(scene); });
    }
    refresh();
}

void EditorSequenceTab::onDetached()
{
    if (_layer != nullptr) {
        _layer->clearSequenceCameraProvider(_providerId);
    }
    UICompoundWidget::onDetached();
}

EditorSequenceTab::~EditorSequenceTab()
{
    // onDetached normally has run; a tab destroyed without it (document
    // closed, editor torn down) must still not leave a dangling provider.
    if (_layer != nullptr) {
        _layer->clearSequenceCameraProvider(_providerId);
    }
}

Entity* EditorSequenceTab::viewportSequenceCamera(Scene& scene)
{
    // The player owns the whole decision (loaded + playing + follow switch +
    // one unambiguous camera entity), so stopping playback needs no cleanup.
    return _player.boundCameraEntity(scene);
}

void EditorSequenceTab::tick(float deltaSeconds)
{
    applyPendingOpen();
    if (_player.isPlaying()) {
        // Clamp a stalled frame: a tab that was hidden for a while must not
        // jump the scene through minutes of sequence in one tick.
        const double dt = static_cast<double>(std::clamp(deltaSeconds, 0.0f, 0.25f));
        markPreviewWrite(_player.advance(dt));
    }
    refresh();
}

bool EditorSequenceTab::isPlayMode() const
{
    return _app && (_app->isRuntimeMode() || _app->isSimulationMode());
}

void EditorSequenceTab::applyPendingOpen()
{
    const std::string pending = _layer->pendingSequencePath();
    if (pending.empty()) {
        return;
    }
    _layer->clearPendingSequencePath();
    if (pending == _displayPath && _player.isLoaded()) {
        return;
    }

    std::string filePath = pending;
    if (VirtualFileSystem* vfs = VirtualFileSystem::get()) {
        const std::filesystem::path translated = vfs->translatePath(filePath);
        std::error_code ec;
        if (!translated.empty() && std::filesystem::exists(translated, ec)) {
            filePath = translated.string();
        }
    }

    // Bind against the scene being edited here, so an unknown entity, component
    // or field is reported while the document is opened, not on the first
    // played frame. Binding is read-only; the Preview gate still decides
    // whether any frame is written.
    if (!_player.load(filePath, _layer->getViewportInteractionScene(), _layer->getCurrentScenePath())) {
        // error() carries the reason; refresh() puts it on the panel. The path
        // shown stays the one that is actually loaded, not the one refused.
        return;
    }
    _displayPath = pending;
    // Opening a document is not a preview: park the scene on frame 0 through
    // the same gate playback uses.
    markPreviewWrite(_player.stop());
}

void EditorSequenceTab::markPreviewWrite(uint32_t applied)
{
    if (applied > 0 && !isPlayMode()) {
        _layer->markSceneDirty();
    }
}

void EditorSequenceTab::refresh()
{
    const bool     bLoaded  = _player.isLoaded();
    const bool     bPlaying = _player.isPlaying();
    const uint64_t duration = _player.frameCount();
    const double   fps      = static_cast<double>(_player.frameRate());

    _nameText->setText(_displayPath.empty() ? "(no sequence)"
                                            : std::filesystem::path(_displayPath).filename().string());
    _pathText->setText(_displayPath);
    _errorText->setText(_player.error());

    _playButton->setEnabled(bLoaded && !bPlaying && duration > 0);
    _pauseButton->setEnabled(bLoaded && bPlaying);
    _stopButton->setEnabled(bLoaded);
    _loopBox->setChecked(bLoaded && _player.isLoopEnabled());
    _previewBox->setChecked(_bPreview);
    _followViewportBox->setChecked(_player.isFollowingViewport());
    _frameSlider->setEnabled(bLoaded && duration > 0);
    if (!bLoaded) {
        _frameText->setText("Frame 0 / 0");
        _timeText->setText("");
        return;
    }
    if (duration > 0) {
        const float normalized =
            static_cast<float>(static_cast<double>(_player.currentFrame()) / static_cast<double>(duration));
        if (std::abs(normalized - _frameSlider->_value) > 1e-6f) {
            _bSyncingSlider = true;
            _frameSlider->setValue(normalized);
            _bSyncingSlider = false;
        }
    }

    _frameText->setText(std::format("Frame {} / {}", _player.currentFrame(), duration));
    const double totalSeconds = fps > 0.0 ? static_cast<double>(duration) / fps : 0.0;
    _timeText->setText(
        std::format("{:.2f} s / {:.2f} s  {:.0f} fps", _player.timeSeconds(), totalSeconds, fps));
}

} // namespace ya
