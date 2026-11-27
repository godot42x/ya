#pragma once

#include "Resource/Core/Meta/AssetImportSettings.h"

#include "GUI/Widgets/CompoundWidget.h"

#include <nlohmann/json.hpp>

#include <memory>

namespace ya
{

struct EditorLayer;
struct UIElement;
struct WidgetTree;

/// Retained Asset Inspector tab. The inspected path lives on EditorLayer (the
/// Content Browser writes it); this tab only reads it. Texture preview is the
/// default view; an audio asset swaps it for Play/Stop controls, and the voice
/// itself is owned by the layer, not here.
class EditorAssetInspectorTab : public UICompoundWidget
{
  public:
    explicit EditorAssetInspectorTab(EditorLayer& layer);

    void onAttached() override;
    void onDetached() override;
    void tick(float deltaSeconds) override;

  protected:
    void construct() override;

  private:
    EditorLayer* _layer = nullptr;
    std::shared_ptr<struct UIText> _pathText;
    std::shared_ptr<struct UIText> _statusText;
    std::shared_ptr<struct UIImage> _preview;
    std::shared_ptr<struct UIContainer> _settingsRows;
    std::shared_ptr<class EditorAutoPropertySection> _settingsEditor;
    std::shared_ptr<struct UIButton> _applyButton;
    std::shared_ptr<UIElement> _settingsScroll;
    /// Both the texture-preview and the audio-audition views live in the tree at
    /// once; the inspected asset's type decides which one is visible, so
    /// switching assets never rebuilds the tab.
    std::shared_ptr<struct UIContainer> _audioControls;
    std::shared_ptr<struct UIButton>    _playButton;
    std::shared_ptr<struct UIButton>    _stopButton;

    FTextureImportSettings _settings;
    nlohmann::json         _loadedSettings;
    std::string            _settingsPath;
    std::string            _settingsSidecar;
    bool                   _bSettingsDirty = false;
    bool                   _bExternal = false;

    void refresh();
    void refreshAudioControls();
    void loadSettings(const std::string& path);
    void clearSettings();
    void applySettings();
};

} // namespace ya
