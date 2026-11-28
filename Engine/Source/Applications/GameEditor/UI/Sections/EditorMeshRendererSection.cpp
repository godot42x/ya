#include "GameEditor/UI/Sections/EditorMeshRendererSection.h"

#include "Core/Common/AssetRef.h"
#include "Core/Common/AssetTypeRegistry.h"
#include "Core/Reflection/ReflectionSerializer.h"
#include "ECS/Component/Mesh/MeshRendererComponent.h"
#include "ECS/Entity.h"
#include "GUI/Declarative/Build.h"
#include "GUI/Layout/UIBoxLayout.h"
#include "GUI/Widgets/Controls/Button.h"
#include "GUI/Widgets/Controls/ComboBox.h"
#include "GUI/Widgets/Controls/Container.h"
#include "GUI/Widgets/Controls/Text.h"
#include "GUI/Widgets/WidgetTree.h"
#include "GameEditor/EditorLayer.h"
#include "GameEditor/UI/Ops/EditorPrefabOps.h"
#include "GameEditor/UI/Sections/EditorMaterialParamsEditor.h"
#include "GUI/Tooling/EditorTheme.h"
#include "Resource/Core/Material/MaterialDocument.h"
#include "Resource/Core/Mesh/BuiltinMeshAssets.h"
#include "Scene/Core/Scene.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <format>
#include <utility>

namespace ya
{

namespace
{

Entity* entityOn(EditorLayer* layer, uint64_t uuid)
{
    if (layer == nullptr || uuid == 0) {
        return nullptr;
    }
    Scene* scene = layer->getHierarchyScene();
    if (scene == nullptr) {
        return nullptr;
    }
    Entity* entity = scene->getEntityByUUID(uuid);
    return (entity != nullptr && entity->isValid()) ? entity : nullptr;
}

MeshRendererComponent* rendererOn(EditorLayer* layer, uint64_t uuid)
{
    Entity* entity = entityOn(layer, uuid);
    return entity != nullptr ? entity->tryGetComponent<MeshRendererComponent>() : nullptr;
}

const FMaterialDocument* resolveMaterialDocument(const AssetId& id)
{
    MaterialAssetRef ref;
    ref.setAssetId(id, {});
    return ref.get();
}

std::string materialFolderForScene(const std::string& scenePath)
{
    const std::string marker = "/Scenes/";
    const std::size_t at = scenePath.rfind(marker);
    if (at == std::string::npos) {
        return "ProjectContent://Materials/";
    }
    return scenePath.substr(0, at) + "/Materials/";
}

std::string safeMaterialFileName(std::string name)
{
    name = std::filesystem::path(name).filename().string();
    std::string cleaned;
    for (const char c : name) {
        const unsigned char uc = static_cast<unsigned char>(c);
        if (std::isalnum(uc) != 0 || c == '_' || c == '-' || c == '.') {
            cleaned.push_back(c);
        }
        else if (c == ' ') {
            cleaned.push_back('_');
        }
    }
    if (cleaned.empty()) {
        cleaned = "Material";
    }
    const std::string materialExtension = assetTypeExtension(type_index_v<MaterialAssetRef>);
    if (materialExtension.empty() || cleaned.ends_with(materialExtension)) {
        // No registered material type: leave the typed name alone rather than
        // invent a suffix here. With the type known, the name already carries it.
        return cleaned;
    }
    // A user-typed .json is dropped only so "Name.json" cannot become
    // "Name.json.ya.material.json"; it is not a material spelling this code accepts.
    // asset-type-waiver: drops a typed .json before appending the material type's extension, not a type table
    if (cleaned.size() >= 5 && cleaned.compare(cleaned.size() - 5, 5, ".json") == 0) {
        cleaned.erase(cleaned.size() - 5);
    }
    cleaned += materialExtension;
    return cleaned;
}

} // namespace

EditorMeshRendererSection::EditorMeshRendererSection(std::string name, EditorLayer& layer, uint64_t entityUuid,
                                                     std::function<void()> onMutated,
                                                     EditorAssetPickerCallback assetPicker,
                                                     EditorRevealAssetCallback revealAsset,
                                                     EditorStringPrompt stringPrompt)
    : UICompoundWidget(std::move(name), "panel")
    , _layer(&layer)
    , _entityUuid(entityUuid)
    , _onMutated(std::move(onMutated))
    , _assetPicker(std::move(assetPicker))
    , _revealAsset(std::move(revealAsset))
    , _stringPrompt(std::move(stringPrompt))
{
}

void EditorMeshRendererSection::construct()
{
    _rows = ui::column("MeshRendererRows").setSpacing(editor_density::kRowSpacing).share();
    auto addSlot = ui::button("MeshRendererAddSlot", "+ Add Material Slot")
                       .setOnClick([this]() {
                           MeshRendererComponent* renderer = rendererOn(_layer, _entityUuid);
                           if (renderer == nullptr) {
                               return;
                           }
                           renderer->materials.emplace_back();
                           noteMutated();
                           _fingerprint.clear();
                       })
                       .share();
    auto root = ui::column("MeshRendererRoot")
                    .setSpacing(editor_density::kRowSpacing)
                    .child(std::move(addSlot),
                           ui::boxSlot().preferredSize({0.0f, editor_density::kToolbarHeight}))
                    .child(_rows)
                    .release();
    addDetachedChild(root);
}

void EditorMeshRendererSection::noteMutated()
{
    if (Entity* entity = entityOn(_layer, _entityUuid)) {
        if (Scene* scene = entity->getScene()) {
            scene->notifyComponentEdited(entity->getHandle(), type_index_v<MeshRendererComponent>);
        }
        (void)recordPrefabOverride(*entity, "MeshRendererComponent", "materials");
    }
    if (_onMutated) {
        _onMutated();
    }
}

std::string EditorMeshRendererSection::fingerprint() const
{
    MeshRendererComponent* renderer = rendererOn(_layer, _entityUuid);
    if (renderer == nullptr) {
        return {};
    }
    std::string out = renderer->mesh.getAssetId().toString();
    out += '|';
    out += std::to_string(renderer->materials.size());
    for (const FMaterialSlot& slot : renderer->materials) {
        out += '|';
        out += slot.asset.getAssetId().toString();
        out += ':';
        out += slot.inPlace.family;
        out += ':';
        out += std::to_string(reinterpret_cast<std::uintptr_t>(slot.inPlace.paramsData()));
    }
    return out;
}

void EditorMeshRendererSection::rebuild(WidgetTree& tree)
{
    if (!_rows) {
        return;
    }
    for (const std::shared_ptr<UIElement>& child : _rowWidgets) {
        if (child && child->isAttached()) {
            tree.detach(*child);
        }
    }
    _rowWidgets.clear();

    MeshRendererComponent* renderer = rendererOn(_layer, _entityUuid);
    if (renderer == nullptr) {
        auto missing = ui::text(_name + "Missing", "No MeshRendererComponent").setStyleKey("text.muted").share();
        ui::attach(tree, *_rows, missing);
        _rowWidgets.push_back(missing);
        return;
    }

    // Mesh identity: the six engine primitives. Authored mesh assets are not
    // listed by name here; the picker writes an id and the combo shows a dash.
    auto meshRow = ui::row(_name + "MeshRow").setSpacing(editor_density::kControlSpacing).share();
    ui::attach(tree, *_rows, meshRow);
    auto meshLabel = ui::text(_name + "MeshLabel", "Mesh").setStyleKey("text.muted").share();
    ui::attach(tree, *meshRow, meshLabel,
                ui::boxSlot().preferredSize({editor_density::kLabelColumn, editor_density::kRowHeight}));
    auto meshCombo = ui::comboBox(_name + "Mesh").share();
    std::vector<std::string> meshNames{"(none)"};
    int selectedMesh = 0;
    const AssetId meshId = renderer->mesh.getAssetId();
    for (std::size_t i = 0; i < kBuiltinMeshAssets.size(); ++i) {
        meshNames.emplace_back(kBuiltinMeshAssets[i].name);
        if (!meshId.isNil() && meshId == builtinMeshIds()[i]) {
            selectedMesh = static_cast<int>(meshNames.size()) - 1;
        }
    }
    meshCombo->_items = std::move(meshNames);
    meshCombo->setSelectedIndex(selectedMesh, false);
    meshCombo->_onSelectionChanged = [this](int index) {
        MeshRendererComponent* current = rendererOn(_layer, _entityUuid);
        if (current == nullptr) {
            return;
        }
        if (index <= 0) {
            current->mesh = MeshAssetRef{};
        }
        else {
            const std::size_t builtinIndex = static_cast<std::size_t>(index - 1);
            if (builtinIndex >= kBuiltinMeshAssets.size()) {
                return;
            }
            current->mesh.setAssetId(builtinMeshIds()[builtinIndex],
                                     builtinMeshHint(kBuiltinMeshAssets[builtinIndex].geometry));
        }
        noteMutated();
        _fingerprint.clear();
    };
    ui::attach(tree, *meshRow, meshCombo, ui::boxSlot().fillWidth());
    _rowWidgets.push_back(meshRow);

    for (std::size_t slotIndex = 0; slotIndex < renderer->materials.size(); ++slotIndex) {
        auto slotColumn = ui::column(std::format("{}Slot{}", _name, slotIndex))
                              .setSpacing(editor_density::kRowSpacing)
                              .share();
        ui::attach(tree, *_rows, slotColumn);
        auto titleRow = ui::row(std::format("{}Slot{}Title", _name, slotIndex))
                            .setSpacing(editor_density::kControlSpacing)
                            .share();
        ui::attach(tree, *slotColumn, titleRow);
        auto title = ui::text(std::format("{}Slot{}Label", _name, slotIndex),
                              std::format("Material {}", slotIndex))
                         .share();
        auto remove = ui::button(std::format("{}Slot{}Remove", _name, slotIndex), "Remove")
                          .setOnClick([this, slotIndex]() {
                              MeshRendererComponent* current = rendererOn(_layer, _entityUuid);
                              if (current == nullptr || slotIndex >= current->materials.size()) {
                                  return;
                              }
                              current->materials.erase(current->materials.begin() +
                                                       static_cast<std::ptrdiff_t>(slotIndex));
                              noteMutated();
                              _fingerprint.clear();
                          })
                          .share();
        ui::attach(tree, *titleRow, title, ui::boxSlot().fillWidth());
        ui::attach(tree, *titleRow, remove, ui::boxSlot().preferredSize({78.0f, editor_density::kRowHeight}));

        FMaterialSlot& slot = renderer->materials[slotIndex];
        auto assetRow = ui::row(std::format("{}Slot{}AssetRow", _name, slotIndex))
                            .setSpacing(editor_density::kControlSpacing)
                            .share();
        ui::attach(tree, *slotColumn, assetRow);
        auto select = ui::button(std::format("{}Slot{}Select", _name, slotIndex), "Select Asset")
                          .setOnClick([this, slotIndex]() {
                              if (!_assetPicker) {
                                  return;
                              }
                              MeshRendererComponent* current = rendererOn(_layer, _entityUuid);
                              if (current == nullptr || slotIndex >= current->materials.size()) {
                                  return;
                              }
                              _assetPicker(type_index_v<MaterialAssetRef>,
                                           current->materials[slotIndex].asset.getPath(),
                                           [this, slotIndex](std::string path) {
                                               MeshRendererComponent* picked = rendererOn(_layer, _entityUuid);
                                               if (picked == nullptr || slotIndex >= picked->materials.size()) {
                                                   return;
                                               }
                                               MaterialAssetRef ref;
                                               ref.setPath(path);
                                               if (!ref.hasAsset()) {
                                                   YA_CORE_WARN("Material asset '{}' has no identity", path);
                                                   return;
                                               }
                                               picked->materials[slotIndex].asset = ref;
                                               picked->materials[slotIndex].inPlace.reset();
                                               noteMutated();
                                               _fingerprint.clear();
                                           });
                          })
                          .share();

        if (slot.asset.hasAsset()) {
            auto pathText = ui::text(std::format("{}Slot{}AssetPath", _name, slotIndex),
                                     slot.asset.getHint().empty() ? slot.asset.getAssetId().toString()
                                                                  : slot.asset.getHint())
                                .setStyleKey("text.muted")
                                .setWrap(true)
                                .share();
            auto makeUniqueButton = ui::button(std::format("{}Slot{}MakeUnique", _name, slotIndex), "Make Unique")
                                        .setOnClick([this, slotIndex]() { makeUnique(slotIndex); })
                                        .share();
            auto clear = ui::button(std::format("{}Slot{}ClearAsset", _name, slotIndex), "Clear")
                             .setOnClick([this, slotIndex]() {
                                 MeshRendererComponent* current = rendererOn(_layer, _entityUuid);
                                 if (current == nullptr || slotIndex >= current->materials.size()) {
                                     return;
                                 }
                                 current->materials[slotIndex].asset = MaterialAssetRef{};
                                 noteMutated();
                                 _fingerprint.clear();
                             })
                             .share();
            ui::attach(tree, *assetRow, select, ui::boxSlot().preferredSize({104.0f, editor_density::kRowHeight}));
            ui::attach(tree, *assetRow, makeUniqueButton,
                        ui::boxSlot().preferredSize({104.0f, editor_density::kRowHeight}));
            ui::attach(tree, *assetRow, clear, ui::boxSlot().preferredSize({70.0f, editor_density::kRowHeight}));
            ui::attach(tree, *slotColumn, pathText);
            if (_revealAsset) {
                auto reveal = ui::button(std::format("{}Slot{}Reveal", _name, slotIndex), "Show in Content")
                                  .setOnClick([this, slotIndex]() {
                                      MeshRendererComponent* current = rendererOn(_layer, _entityUuid);
                                      if (current == nullptr || slotIndex >= current->materials.size() ||
                                          !_revealAsset) {
                                          return;
                                      }
                                      _revealAsset(current->materials[slotIndex].asset.getPath());
                                  })
                                  .share();
                ui::attach(tree, *slotColumn, reveal,
                            ui::boxSlot().preferredSize({132.0f, editor_density::kRowHeight}));
            }
        }
        else {
            auto params = std::make_shared<EditorMaterialParamsEditor>(
                std::format("{}Slot{}Params", _name, slotIndex),
                [this, slotIndex]() -> FInPlaceMaterial* {
                    MeshRendererComponent* current = rendererOn(_layer, _entityUuid);
                    if (current == nullptr || slotIndex >= current->materials.size()) {
                        return nullptr;
                    }
                    return &current->materials[slotIndex].inPlace;
                },
                _assetPicker, _revealAsset, [this]() { noteMutated(); });
            ui::attach(tree, *slotColumn, params);
            auto buttons = ui::row(std::format("{}Slot{}Actions", _name, slotIndex))
                               .setSpacing(editor_density::kControlSpacing)
                               .share();
            ui::attach(tree, *slotColumn, buttons);
            if (slot.inPlace.hasFamily()) {
                auto saveAs = ui::button(std::format("{}Slot{}SaveAs", _name, slotIndex), "Save as Material Asset...")
                                  .setOnClick([this, slotIndex]() {
                                      if (!_stringPrompt) {
                                          return;
                                      }
                                      Entity* owner = entityOn(_layer, _entityUuid);
                                      const std::string base = owner != nullptr ? owner->name : "Material";
                                      _stringPrompt("Save Material Asset", base + "_Material",
                                                    [this, slotIndex](std::string name) {
                                                        saveInPlaceAsAsset(slotIndex, name);
                                                    });
                                  })
                                  .share();
                ui::attach(tree, *buttons, saveAs, ui::boxSlot().preferredSize({190.0f, editor_density::kRowHeight}));
            }
        }
        _rowWidgets.push_back(slotColumn);
    }
}

void EditorMeshRendererSection::makeUnique(std::size_t slotIndex)
{
    MeshRendererComponent* renderer = rendererOn(_layer, _entityUuid);
    if (renderer == nullptr || slotIndex >= renderer->materials.size()) {
        return;
    }
    FMaterialSlot& slot = renderer->materials[slotIndex];
    const FMaterialDocument* document = slot.asset.get();
    if (document == nullptr) {
        return;
    }
    FComposedMaterialParams composed;
    std::string error;
    if (!composeMaterialEffectiveParams(document->material, &resolveMaterialDocument, composed, error)) {
        YA_CORE_ERROR("Make Unique: cannot compose material '{}': {}", slot.asset.getHint(), error);
        return;
    }
    FInPlaceMaterial unique;
    if (!unique.setFamily(document->material.family, error)) {
        YA_CORE_ERROR("Make Unique: cannot create family '{}': {}", document->material.family, error);
        return;
    }
    const nlohmann::json params =
        ReflectionSerializer::serializeByRuntimeReflection(composed.get(), composed.paramsType);
    ReflectionSerializer::deserializeByRuntimeReflection(unique.paramsData(), unique.paramsType(), params, "");
    slot.inPlace = std::move(unique);
    slot.asset = MaterialAssetRef{};
    noteMutated();
    _fingerprint.clear();
}

void EditorMeshRendererSection::saveInPlaceAsAsset(std::size_t slotIndex, const std::string& name)
{
    MeshRendererComponent* renderer = rendererOn(_layer, _entityUuid);
    if (renderer == nullptr || slotIndex >= renderer->materials.size()) {
        return;
    }
    FMaterialSlot& slot = renderer->materials[slotIndex];
    if (!slot.inPlace.hasFamily()) {
        return;
    }
    const std::string scenePath = _layer != nullptr ? _layer->getCurrentScenePath() : std::string{};
    const std::string folder = materialFolderForScene(scenePath);
    const std::string path = folder + safeMaterialFileName(name);

    FMaterialDocument document;
    document.header.type = "material";
    document.header.version = 1;
    document.header.uuid = AssetId::generate();
    document.material = slot.inPlace;
    std::string error;
    if (!writeMaterialDocumentFile(document, path, &resolveMaterialDocument, error)) {
        YA_CORE_ERROR("Save Material Asset '{}' failed: {}", path, error);
        return;
    }
    if (const IAssetRefResolver* resolver = getAssetRefResolver()) {
        resolver->refresh();
    }
    MaterialAssetRef ref;
    ref.setPath(path);
    if (!ref.hasAsset()) {
        YA_CORE_ERROR("Save Material Asset '{}' was written but cannot be resolved", path);
        return;
    }
    slot.asset = ref;
    slot.inPlace.reset();
    noteMutated();
    _fingerprint.clear();
}

void EditorMeshRendererSection::sync(WidgetTree& tree)
{
    const std::string current = fingerprint();
    if (current == _fingerprint) {
        return;
    }
    _fingerprint = current;
    rebuild(tree);
}

} // namespace ya
