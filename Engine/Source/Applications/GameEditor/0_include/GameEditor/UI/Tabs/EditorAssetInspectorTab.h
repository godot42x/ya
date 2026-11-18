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
/// Content Browser writes it); this tab only reads it.
class EditorAssetInspectorTab : public UICompoundWidget
{
  public:
    explicit EditorAssetInspectorTab(EditorLayer& layer);

    void onAttached() override;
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

    FTextureImportSettings _settings;
    nlohmann::json         _loadedSettings;
    std::string            _settingsPath;
    std::string            _settingsSidecar;
    bool                   _bSettingsDirty = false;
    bool                   _bExternal = false;

    void refresh();
    void loadSettings(const std::string& path);
    void clearSettings();
    void applySettings();
};

} // namespace ya
