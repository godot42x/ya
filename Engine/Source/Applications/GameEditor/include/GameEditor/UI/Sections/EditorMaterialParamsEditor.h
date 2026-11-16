#pragma once

#include "GUI/Widgets/CompoundWidget.h"
#include "GameEditor/UI/Dialogs/EditorAssetPicker.h"

#include <functional>
#include <memory>
#include <string>

namespace ya
{

struct FInPlaceMaterial;
class EditorAutoPropertySection;
struct UIContainer;
struct UIComboBox;
struct WidgetTree;

/// Edits one FInPlaceMaterial: family selection plus the reflected family
/// parameter struct bound directly into EditorAutoPropertySection. The owner
/// supplies the accessor so the same widget serves an entity material slot and
/// a standalone .ya.material.json document.
class EditorMaterialParamsEditor final : public UICompoundWidget
{
  public:
    using Accessor = std::function<FInPlaceMaterial*()>;

    EditorMaterialParamsEditor(std::string name,
                               Accessor accessor,
                               EditorAssetPickerCallback assetPicker = {},
                               EditorRevealAssetCallback revealAsset = {},
                               std::function<void()> onMutated = {});

    void sync(WidgetTree& tree);
    void tick(float deltaSeconds) override;

  protected:
    void construct() override;

  private:
    Accessor                  _accessor;
    EditorAssetPickerCallback _assetPicker;
    EditorRevealAssetCallback _revealAsset;
    std::function<void()>     _onMutated;
    std::shared_ptr<UIContainer> _rows;
    std::shared_ptr<UIComboBox>  _familyCombo;
    std::shared_ptr<EditorAutoPropertySection> _params;
    std::string               _fingerprint;

    void rebuild(WidgetTree& tree);
    void clearRows(WidgetTree& tree);
    void noteMutated();
};

} // namespace ya
