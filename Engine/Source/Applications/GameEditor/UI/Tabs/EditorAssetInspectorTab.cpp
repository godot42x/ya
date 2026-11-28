#include "GameEditor/UI/Tabs/EditorAssetInspectorTab.h"

#include "Core/Reflection/Reflection.h"
#include "Core/Reflection/ReflectionSerializer.h"
#include "Core/System/Path.h"
#include "Core/System/VirtualFileSystem.h"
#include "GUI/Declarative/Build.h"
#include "GUI/Layout/UILayout.h"
#include "GUI/Widgets/Controls/Button.h"
#include "GUI/Widgets/Controls/Container.h"
#include "GUI/Widgets/Controls/Image.h"
#include "GUI/Widgets/Controls/Panel.h"
#include "GUI/Widgets/Controls/ScrollViewport.h"
#include "GUI/Widgets/Controls/Text.h"
#include "GUI/Widgets/WidgetTree.h"
#include "GameEditor/Inspector/PropertyGraph.h"
#include "GameEditor/UI/Sections/EditorAutoPropertySection.h"
#include "GameEditor/EditorLayer.h"
#include "GameEditor/Localization/EditorLocalization.h"
#include "GameEditor/UI/Shell/EditorListRows.h"
#include "Resource/Core/Tooling/AssetOperations.h"

#include <nlohmann/json.hpp>

namespace ya
{

namespace
{

/// The audition's status line. `editorTr` keys keep the states localized while
/// their English source stays the fallback, so an untranslated table is still
/// readable.
[[nodiscard]] std::string audioPreviewStatusText(EAudioPreviewState state)
{
    switch (state) {
    case EAudioPreviewState::Playing:
        return EditorLocalization::editorTr("editor.asset.preview.playing", "Playing");
    case EAudioPreviewState::NoDevice:
        return EditorLocalization::editorTr("editor.asset.preview.no_device", "No audio device");
    case EAudioPreviewState::Failed:
        return EditorLocalization::editorTr("editor.asset.preview.failed", "Could not play audio");
    case EAudioPreviewState::Idle:
        break;
    }
    return EditorLocalization::editorTr("editor.asset.preview.idle", "Stopped");
}

} // namespace

EditorAssetInspectorTab::EditorAssetInspectorTab(EditorLayer& layer)
    : UICompoundWidget("AssetInspectorBody", "panel.canvas")
    , _layer(&layer)
{
    enableTick();
}

void EditorAssetInspectorTab::construct()
{
    auto pathText = ui::text("AssetInspectorPath").setText("No asset selected").setStyleKey("text.muted").share();
    auto statusText = ui::text("AssetInspectorStatus")
                          .setText("Select a texture in Content Browser")
                          .setStyleKey("text.muted")
                          .share();
    auto preview = ui::image("AssetInspectorPreview")
                       .setStyleKey("image")
                       .setScaleMode(EImageScaleMode::Contain)
                       .share();
    auto settingsRows = ui::column("AssetInspectorSettings").setSpacing(2.0f).share();
    auto apply = ui::button("AssetInspectorApply", "Apply & Reimport")
                     .setOnClick([this]() { applySettings(); })
                     .share();
    auto settingsScroll = ui::scroll("AssetInspectorSettingsScroll")
                              .setAxis(EScrollAxis::Vertical)
                              .child(settingsRows, ui::contentSlot().fill())
                              .share();

    // Audition controls. Both this row and the texture views stay in the tree;
    // refresh() collapses whichever the inspected asset does not use. The labels
    // carry dotted keys rather than the short "Play"/"Stop" source keys: those
    // already mean the runtime's Play/Stop in the editor table, and an audition
    // is playback of a clip, not the play session.
    EditorLayer* layer = _layer;
    auto playButton = labeledButton("AssetInspectorPlay", "editor.asset.preview.play", "Play")
                          .setOnClick([layer]() {
                              if (layer) {
                                  layer->playAudioPreview(layer->inspectedAssetPath());
                              }
                          });
    _playButton = playButton.share();
    auto stopButton = labeledButton("AssetInspectorStop", "editor.asset.preview.stop", "Stop")
                          .setOnClick([layer]() {
                              if (layer) {
                                  layer->stopAudioPreview();
                              }
                          });
    _stopButton = stopButton.share();

    auto audioControls = ui::row("AssetInspectorAudioControls")
                             .setSpacing(6.0f)
                             .child(_playButton, ui::boxSlot().preferredSize({72.0f, 24.0f}))
                             .child(_stopButton, ui::boxSlot().preferredSize({72.0f, 24.0f}))
                             .setVisibility(EWidgetVisibility::Collapsed);
    _audioControls = audioControls.share();

    _pathText       = pathText;
    _statusText     = statusText;
    _preview        = preview;
    _settingsRows   = settingsRows;
    _settingsScroll = settingsScroll;
    _applyButton    = apply;

    addDetachedChild(ui::border("AssetInspectorBodyInner")
        .setStyleKey("panel.canvas")
        .setPadding(FMargin::all(12.0f))
        .child(ui::column("AssetInspectorColumn")
                   .setSpacing(8.0f)
                   .child(pathText)
                   .child(preview, FBoxSlotArgs{.preferredSize = {0.0f, 180.0f}})
                   .child(_audioControls)
                   .child(statusText)
                   .child(apply, ui::boxSlot().preferredSize({180.0f, 28.0f}))
                   .child(settingsScroll, ui::boxSlot().fill())
                   .release(),
               ui::contentSlot().fill())
        .release());
}

void EditorAssetInspectorTab::onAttached()
{
    refresh();
}

void EditorAssetInspectorTab::onDetached()
{
    // The audition belongs to this tab's view. When the tab leaves the tree --
    // closed, or its dock stack now shows another tab -- its Play/Stop controls
    // are no longer reachable, so the voice must not keep sounding.
    if (_layer) {
        _layer->stopAudioPreview();
    }
}

void EditorAssetInspectorTab::tick(float)
{
    refresh();
}

namespace
{

AssetOperations makeOperations()
{
    AssetOperations::FOptions options;
    if (VirtualFileSystem* vfs = VirtualFileSystem::get()) {
        options.projectRoot = vfs->translatePath(FPaths::ProjectDir()).string();
        options.contentRoot = vfs->translatePath(FPaths::ProjectContentDir()).string();
        options.engineRoot  = vfs->translatePath(FPaths::EngineDir()).string();
    }
    return AssetOperations(std::move(options));
}

} // namespace

void EditorAssetInspectorTab::refresh()
{
    const std::string&              path      = _layer->inspectedAssetPath();
    const bool                      bHasAsset = !path.empty();
    const EEditorAssetInspectorView view      = editorAssetInspectorViewForPath(path);
    const bool                      bAudio    = view == EEditorAssetInspectorView::Audio;

    _pathText->setText(bHasAsset ? path : "No asset selected");

    if (bAudio) {
        // Audition view: drop any texture-import state from a previous asset and
        // hide the texture-only controls; refreshAudioControls() shows Play/Stop.
        if (!_settingsPath.empty() || _settingsEditor) {
            clearSettings();
        }
        _preview->setVisibility(EWidgetVisibility::Collapsed);
        _applyButton->setVisibility(EWidgetVisibility::Collapsed);
        _settingsScroll->setVisibility(EWidgetVisibility::Collapsed);
        _statusText->setText(audioPreviewStatusText(_layer->audioPreviewState()));
        refreshAudioControls();
        return;
    }

    // Texture (or nothing) keeps the preview + import-settings view.
    _audioControls->setVisibility(EWidgetVisibility::Collapsed);
    _preview->setVisibility(EWidgetVisibility::Visible);
    _applyButton->setVisibility(EWidgetVisibility::Visible);
    _settingsScroll->setVisibility(EWidgetVisibility::Visible);

    if (!bHasAsset) {
        if (!_settingsPath.empty() || _settingsEditor) {
            clearSettings();
        }
        _preview->setAssetPath(path);
        _preview->setResourceMissing(false);
        _statusText->setText("Select a texture in Content Browser");
        _applyButton->setEnabled(false);
        return;
    }

    _preview->setAssetPath(path);
    _preview->setScaleMode(EImageScaleMode::Contain);
    _preview->setResourceMissing(false);

    if (path != _settingsPath) {
        // A freshly selected texture starts from its preview caption; loadSettings
        // may then replace it with a finding.
        _statusText->setText("Texture preview");
        loadSettings(path);
    }
    _applyButton->setEnabled(_settingsEditor != nullptr && _bSettingsDirty);
    if (_settingsEditor == nullptr && _statusText->getText().empty()) {
        _statusText->setText(_bExternal ? "External override; Apply writes Project://.ya-meta"
                                        : "Import settings; Apply writes the sidecar and reimports");
    }
}

void EditorAssetInspectorTab::refreshAudioControls()
{
    // A looping audition is either running or not; Play restarts are a Stop
    // followed by Play, so the pair reads as the two states it really has.
    const bool bPlaying = _layer->isAudioPreviewPlaying();
    _audioControls->setVisibility(EWidgetVisibility::Visible);
    _playButton->setEnabled(!bPlaying);
    _stopButton->setEnabled(bPlaying);
}

void EditorAssetInspectorTab::clearSettings()
{
    _settingsEditor.reset();
    _settingsPath.clear();
    _settingsSidecar.clear();
    _loadedSettings = nlohmann::json::object();
    _bSettingsDirty = false;
    _bExternal      = false;
    if (_settingsRows) {
        if (WidgetTree* tree = getTree()) {
            const std::vector<UIElementRef> children = _settingsRows->getChildren();
            for (const UIElementRef& child : children) {
                if (child && child->isAttached()) {
                    tree->detach(*child);
                }
            }
        }
    }
}

void EditorAssetInspectorTab::loadSettings(const std::string& path)
{
    clearSettings();
    if (path.empty() || !_settingsRows) {
        return;
    }

    AssetOperations operations = makeOperations();
    const FAssetSettingsReport report = operations.importSettings(path);
    _settingsPath    = path;
    _settingsSidecar = report.sidecarPath;
    _bExternal       = report.bExternal;
    if (!report.findings.empty()) {
        _statusText->setText(report.findings.front().code + ": " + report.findings.front().message);
        return;
    }
    if (report.importer.empty()) {
        _statusText->setText("No texture import settings for this asset");
        return;
    }

    _settings = FTextureImportSettings{};
    ReflectionSerializer::deserializeByRuntimeReflection(
        &_settings, type_index_v<FTextureImportSettings>, report.settings, "TextureImportSettings");
    _loadedSettings = ReflectionSerializer::serializeByRuntimeReflection(
        &_settings, type_index_v<FTextureImportSettings>);

    PropertyGraph graph = PropertyGraph::build(type_index_v<FTextureImportSettings>, {&_settings});
    _settingsEditor = std::make_shared<EditorAutoPropertySection>(
        "AssetInspectorImportSettings", std::move(graph), nullptr, "AssetInspectorImportSettings");
    _settingsEditor->setOnMutated([this]() {
        _bSettingsDirty = true;
        if (_applyButton) {
            _applyButton->setEnabled(true);
        }
    });
    if (WidgetTree* tree = getTree()) {
        // ya-lint: allow-ui-attach the import-settings section is created after the sidecar is read and attached once to its host rows container.
        ui::attach(*tree, *_settingsRows, _settingsEditor);
    }
}

void EditorAssetInspectorTab::applySettings()
{
    if (_settingsPath.empty() || _settingsEditor == nullptr) {
        return;
    }
    const nlohmann::json current = ReflectionSerializer::serializeByRuntimeReflection(
        &_settings, type_index_v<FTextureImportSettings>);
    nlohmann::json changed = nlohmann::json::object();
    for (const auto& [key, value] : current.items()) {
        if (!_loadedSettings.contains(key) || _loadedSettings[key] != value) {
            changed[key] = value;
        }
    }
    if (changed.empty()) {
        _statusText->setText("No import setting changes");
        _bSettingsDirty = false;
        _applyButton->setEnabled(false);
        return;
    }

    AssetOperations operations = makeOperations();
    const FAssetSettingsReport written = operations.updateImportSettings(_settingsPath, changed);
    if (!written.findings.empty()) {
        _statusText->setText(written.findings.front().code + ": " + written.findings.front().message);
        return;
    }
    if (!written.bChanged) {
        _statusText->setText("Import settings unchanged");
        _bSettingsDirty = false;
        _applyButton->setEnabled(false);
        return;
    }

    const FAssetImportReport imported = operations.importAsset(_settingsPath, true);
    _loadedSettings = current;
    _bSettingsDirty = false;
    _applyButton->setEnabled(false);
    if (!imported.findings.empty()) {
        _statusText->setText(imported.findings.front().code + ": " + imported.findings.front().message);
        return;
    }
    _statusText->setText(imported.imported > 0 ? "Applied and reimported" : "Applied; import was up to date");
}

} // namespace ya
