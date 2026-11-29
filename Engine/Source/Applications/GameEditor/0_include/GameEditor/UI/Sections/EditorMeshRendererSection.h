#pragma once

#include "Core/Api.h"
#include "GUI/Widgets/CompoundWidget.h"
#include "GameEditor/Inspector/EditorComponentSectionRegistry.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace ya
{

class EditorMaterialParamsEditor;
struct UIContainer;
struct WidgetTree;

/// Godot-style MeshRenderer section: primitive mesh choice plus one material
/// row per slot. A slot bound to an asset shows the asset and Make Unique;
/// an in-place slot edits its reflected family parameters directly.
class YA_GAME_EDITOR_API EditorMeshRendererSection final : public UICompoundWidget
{
  public:
    EditorMeshRendererSection(std::string name, EditorLayer& layer, uint64_t entityUuid,
                              std::function<void()> onMutated,
                              EditorAssetPickerCallback assetPicker,
                              EditorRevealAssetCallback revealAsset,
                              EditorStringPrompt stringPrompt);

    void sync(WidgetTree& tree);

  protected:
    void construct() override;

  private:
    EditorLayer*              _layer = nullptr;
    uint64_t                  _entityUuid = 0;
    std::function<void()>     _onMutated;
    EditorAssetPickerCallback _assetPicker;
    EditorRevealAssetCallback _revealAsset;
    EditorStringPrompt        _stringPrompt;
    std::shared_ptr<UIContainer> _rows;
    std::vector<std::shared_ptr<UIElement>> _rowWidgets;
    std::string               _fingerprint;

    void rebuild(WidgetTree& tree);
    void noteMutated();
    void saveInPlaceAsAsset(std::size_t slotIndex, const std::string& name);
    void makeUnique(std::size_t slotIndex);
    [[nodiscard]] std::string fingerprint() const;
};

} // namespace ya
