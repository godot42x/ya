#include "GameEditor/UI/Sections/EditorMaterialParamsEditor.h"
#include "GUI/Declarative/Build.h"
#include "GUI/Layout/UIBoxLayout.h"
#include "GUI/Widgets/Controls/Button.h"
#include "GUI/Widgets/Controls/ComboBox.h"
#include "GUI/Widgets/Controls/Container.h"
#include "GUI/Widgets/Controls/Text.h"
#include "GUI/Widgets/WidgetTree.h"
#include "GameEditor/UI/Sections/EditorAutoPropertySection.h"
#include "GameEditor/UI/Shell/EditorTheme.h"
#include "Resource/Core/Material/MaterialDocument.h"

#include <format>
#include <utility>

namespace ya
{

EditorMaterialParamsEditor::EditorMaterialParamsEditor(std::string name, Accessor accessor,
                                                       EditorAssetPickerCallback assetPicker,
                                                       EditorRevealAssetCallback revealAsset,
                                                       std::function<void()> onMutated)
    : UICompoundWidget(std::move(name), "panel")
    , _accessor(std::move(accessor))
    , _assetPicker(std::move(assetPicker))
    , _revealAsset(std::move(revealAsset))
    , _onMutated(std::move(onMutated))
{
}

void EditorMaterialParamsEditor::construct()
{
    _rows = ui::column(_name + "Rows").setSpacing(4.0f).share();
    addDetachedChild(_rows);
    enableTick(true);
}

void EditorMaterialParamsEditor::tick(float deltaSeconds)
{
    UICompoundWidget::tick(deltaSeconds);
    if (WidgetTree* tree = getTree()) {
        sync(*tree);
    }
}

void EditorMaterialParamsEditor::noteMutated()
{
    if (FInPlaceMaterial* material = _accessor ? _accessor() : nullptr) {
        material->touch();
    }
    if (_onMutated) {
        _onMutated();
    }
}

void EditorMaterialParamsEditor::clearRows(WidgetTree& tree)
{
    const std::vector<UIElementRef> children = _rows->getChildren();
    for (const UIElementRef& child : children) {
        if (child && child->isAttached()) {
            tree.detach(*child);
        }
    }
    _familyCombo.reset();
    _params.reset();
}

void EditorMaterialParamsEditor::rebuild(WidgetTree& tree)
{
    clearRows(tree);
    FInPlaceMaterial* material = _accessor ? _accessor() : nullptr;
    if (material == nullptr) {
        auto hint = ui::text(_name + "Missing", "No material")
                        .setFontSize(12u)
                        .share();
        ui::attach(tree, *_rows, hint);
        return;
    }

    const std::vector<const FMaterialFamilyDesc*> families = FMaterialFamilyRegistry::instance().families();
    auto familyRow = ui::row(_name + "FamilyRow").setSpacing(6.0f).share();
    ui::attach(tree, *_rows, familyRow);
    auto familyLabel = ui::text(_name + "FamilyLabel", "Family")
                           .setFontSize(12u)
                           .share();
    ui::attach(tree, *familyRow, familyLabel,
                ui::boxSlot().preferredSize({editor_density::kLabelColumn, editor_density::kRowHeight}));
    _familyCombo = ui::comboBox(_name + "Family").share();
    std::vector<std::string> names{"(none)"};
    int selected = 0;
    for (const FMaterialFamilyDesc* family : families) {
        names.push_back(family->name);
        if (family->name == material->family) {
            selected = static_cast<int>(names.size()) - 1;
        }
    }
    _familyCombo->_items = std::move(names);
    _familyCombo->setSelectedIndex(selected, false);
    _familyCombo->_onSelectionChanged = [this](int index) {
        FInPlaceMaterial* current = _accessor ? _accessor() : nullptr;
        if (current == nullptr) {
            return;
        }
        if (index <= 0) {
            current->reset();
        }
        else {
            const std::vector<const FMaterialFamilyDesc*> currentFamilies =
                FMaterialFamilyRegistry::instance().families();
            const std::size_t familyIndex = static_cast<std::size_t>(index - 1);
            if (familyIndex >= currentFamilies.size()) {
                return;
            }
            std::string error;
            if (!current->setFamily(currentFamilies[familyIndex]->name, error)) {
                YA_CORE_ERROR("Material family '{}' cannot be selected: {}", currentFamilies[familyIndex]->name,
                              error);
                return;
            }
        }
        FInPlaceMaterial* after = _accessor ? _accessor() : nullptr;
        _fingerprint = after ? after->family + "|" + std::to_string(after->paramsType()) : std::string{};
        noteMutated();
        if (WidgetTree* attached = getTree()) {
            rebuild(*attached);
        }
    };
    ui::attach(tree, *familyRow, _familyCombo, ui::boxSlot().fillWidth());

    if (!material->hasFamily() || material->paramsData() == nullptr) {
        auto empty = ui::text(_name + "Empty", "Select a family to edit parameters.")
                         .setFontSize(12u)
                         .share();
        ui::attach(tree, *_rows, empty);
        return;
    }

    PropertyGraph graph = PropertyGraph::build(material->paramsType(), {material->paramsData()});
    _params = std::make_shared<EditorAutoPropertySection>(
        _name + "Params", std::move(graph), nullptr, _name,
        _assetPicker, _revealAsset);
    _params->setOnMutated([this]() { noteMutated(); });
    ui::attach(tree, *_rows, _params);
}

void EditorMaterialParamsEditor::sync(WidgetTree& tree)
{
    FInPlaceMaterial* material = _accessor ? _accessor() : nullptr;
    const std::string fingerprint =
        material == nullptr
            ? std::string{"<null>"}
            : std::format("{}|{}|{}", material->family, material->paramsType(),
                          reinterpret_cast<std::uintptr_t>(material->paramsData()));
    if (fingerprint == _fingerprint) {
        return;
    }
    _fingerprint = fingerprint;
    rebuild(tree);
}

} // namespace ya
