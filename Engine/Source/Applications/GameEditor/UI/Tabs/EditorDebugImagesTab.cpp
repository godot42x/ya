#include "GameEditor/UI/Tabs/EditorDebugImagesTab.h"
#include "GameEditor/UI/Tabs/EditorDebugCatalogView.h"

#include "GameEditor/EditorLayer.h"
#include "GUI/Tooling/EditorTheme.h"
#include "GUI/Declarative/Build.h"
#include "GUI/Layout/UILayout.h"
#include "GUI/Widgets/Controls/Border.h"
#include "GUI/Widgets/Controls/Button.h"
#include "GUI/Widgets/Controls/ComboBox.h"
#include "GUI/Widgets/Controls/Container.h"
#include "GUI/Widgets/Controls/Image.h"
#include "GUI/Widgets/Controls/Overlay.h"
#include "GUI/Widgets/Controls/Panel.h"
#include "GUI/Widgets/Controls/ScrollViewport.h"
#include "GUI/Widgets/Controls/Text.h"
#include "GUI/Widgets/Controls/WrapPanel.h"
#include "GUI/Widgets/WidgetTree.h"
#include "RHI/Core/Texture.h"

#include <format>

namespace ya
{
namespace
{
constexpr const char* kChannelNames[4] = {"R", "G", "B", "A"};
constexpr const char* kCubeFaces[6]    = {"PosX", "NegX", "PosY", "NegY", "PosZ", "NegZ"};

/// One channel switch: a single letter that reads as on or off on its own.
/// A button already owns a selected state and paints its selectedFill, so the
/// row needs no label beside the control.
std::shared_ptr<UIButton> makeChannelToggle(const std::string& id, const char* label)
{
    auto button = std::make_shared<UIButton>(id);
    button->setContentPadding({6.0f, 2.0f});
    auto text = std::make_shared<UIText>(id + "Label");
    text->setText(label);
    text->_hAlign = EWidgetAlignH::Center;
    text->_vAlign = EWidgetAlignV::Center;
    button->addDetachedChild(text);
    return button;
}

/// The parent is an element, not a container: a card now hangs off a wrap host
/// as often as off a vertical column. Both expose a box slot for their children,
/// so the slot is reached by casting rather than through UIContainer::getBoxSlot.
UIBoxSlot* boxSlotOf(UIElement& parent, const UIElementRef& child)
{
    if (!child) {
        return nullptr;
    }
    UISlot* slot = parent.getSlotForChild(*child);
    return slot ? slot->as<UIBoxSlot>() : nullptr;
}

/// Mount a child on its parent. Parenting is element-level, so the parent does
/// not have to be in a tree yet and the order of "build the row" versus "mount
/// the row" stops mattering. A refused add leaves the child missing, which
/// reads as an empty row months later, so it fails here instead.
void attachChild(UIElement& parent, const UIElementRef& child, glm::vec2 preferred = {})
{
    parent.addChild(child);
    YA_CORE_ASSERT(child && child->getParent() == &parent,
                   "add '{}' under '{}' was refused",
                   child ? child->_name : "<null>",
                   parent._name);
    if ((preferred.x > 0.0f || preferred.y > 0.0f) && child) {
        if (auto* slot = boxSlotOf(parent, child)) {
            slot->setPreferredSize(preferred);
        }
    }
}

void attachFill(UIElement& parent, const UIElementRef& child, glm::vec2 preferred = {})
{
    parent.addChild(child);
    if (!child) {
        return;
    }
    if (auto* slot = boxSlotOf(parent, child)) {
        slot->setSizeRule(EUIBoxSlotSizeRule::Fill);
        if (preferred.x > 0.0f || preferred.y > 0.0f) {
            slot->setPreferredSize(preferred);
        }
    }
}

/// The card grid for one section. Two columns, so a card is half the panel wide
/// and the pair fills the row instead of leaving a card-sized hole beside each
/// full-width card. Spacing and gaps come from the density tokens the column
/// above already uses.
std::shared_ptr<UIWrapPanel> makeCardGrid(const std::string& id)
{
    auto grid = std::make_shared<UIWrapPanel>(id);
    grid->setColumns(2);
    // Narrowest a card may get before the grid falls back to one column. The ceiling is the
    // 277.6px card a two-column split already gives in the default 1024-wide editor, so the
    // layout that was verified there is preserved rather than reflowed; the floor is set by
    // the control inside a card, which is card - (2 x kPanelInset + kLabelColumn +
    // kControlSpacing) = card - 162: at 270 it keeps 108px, enough for "Viewer 2" whole and
    // "Mip 0 (Rough..." abbreviated. 270 = 2 x kLabelColumn - kSectionSpacing, so the number
    // is spelled through the density tokens instead of being a bare literal.
    grid->setMinColumnWidth(editor_density::kLabelColumn * 2.0f - editor_density::kSectionSpacing);
    grid->setSpacing(editor_density::kSectionSpacing);
    grid->setLineSpacing(editor_density::kSectionSpacing);
    return grid;
}

std::shared_ptr<UIContainer> makeLabeledControlRow(UIContainer&        parent,
                                                   const std::string&  id,
                                                   const char*         label,
                                                   const UIElementRef& control)
{
    auto row = std::make_shared<UIContainer>(id);
    row->setDirection(EWidgetBoxLayout::Horizontal);
    row->setSpacing(editor_density::kControlSpacing);
    attachChild(parent, row);
    auto text = std::make_shared<UIText>(id + "Label");
    text->setText(label);
    text->setStyleKey("text.muted");
    text->_vAlign = EWidgetAlignV::Center;
    attachChild(*row, text, {editor_density::kLabelColumn, editor_density::kRowHeight});
    attachFill(*row, control, {0.0f, editor_density::kToolbarHeight});
    return row;
}

UIElementRef makePreviewWell(const std::string& id, const std::shared_ptr<UIImage>& preview)
{
    // The well is as wide as the card, so the image can report the height its own
    // aspect needs at that width (fit-width) and Contain draws it edge to edge: no
    // letterbox and no stretch, with the card height following the RT ratio.
    preview->setScaleMode(EImageScaleMode::Contain);
    preview->setFitWidth(true);
    preview->setOpaqueSample(true);
    return ui::overlay(id)
        .child(ui::border(id + "Fill")
                   .setStyleKey("panel.canvas")
                   .setVisibility(EWidgetVisibility::HitTestInvisible),
               ui::overlaySlot().fill())
        .child(preview, ui::overlaySlot().fill())
        .release();
}

std::string catalogFingerprint(const RenderViewportDebugCatalog& catalog)
{
    std::string out;
    for (const auto& category : catalog.categories) {
        out += category.id;
        out += '|';
    }
    out += '#';
    for (const auto& slot : catalog.slots) {
        out += slot.label;
        out += ';';
    }
    out += '#';
    for (const auto& group : catalog.groups) {
        out += group.label;
        out += ':';
        out += std::to_string(group.slotCount);
        out += ':';
        out += std::to_string(group.groupSize);
        out += ';';
    }
    return out;
}

[[nodiscard]] const char* groupComboLabel(RenderViewportDebugCatalog::EGroupType type)
{
    switch (type) {
    case RenderViewportDebugCatalog::EGroupType::CubeMapMipFaces:
        return "Mip";
    case RenderViewportDebugCatalog::EGroupType::CubeMapFaces:
        return "Cube";
    case RenderViewportDebugCatalog::EGroupType::Generic:
        return "Item";
    }
    return "Item";
}

[[nodiscard]] const char* itemComboLabel(RenderViewportDebugCatalog::EGroupType type)
{
    switch (type) {
    case RenderViewportDebugCatalog::EGroupType::CubeMapMipFaces:
    case RenderViewportDebugCatalog::EGroupType::CubeMapFaces:
        return "Face";
    case RenderViewportDebugCatalog::EGroupType::Generic:
        return "View";
    }
    return "View";
}
} // namespace

EditorDebugImagesTab::EditorDebugImagesTab(EditorLayer& layer)
    : UICompoundWidget("DebugImagesBody", "panel")
    , _layer(&layer)
{
    enableTick();
}

void EditorDebugImagesTab::construct()
{
    auto category = ui::comboBox("DebugImagesCategory")
                        .setStyleKey(editorStyle(StyleKey::ComboBox))
                        .setOnSelectionChanged([this](int index) {
                            _categoryFilter = index <= 0 ? -1 : index - 1;
                            _structureFingerprint.clear();
                        });
    _categoryCombo = category.share();

    auto status = ui::text("DebugImagesStatus").setStyleKey("text.muted");
    _statusText = status.share();

    _contentHost = ui::column("DebugImagesContent").setSpacing(editor_density::kSectionSpacing).share();

    addDetachedChild(ui::border("DebugImagesBodyInner")
        .setStyleKey("panel")
        .child(ui::scroll("DebugImagesScroll")
                   .setAxis(EScrollAxis::Vertical)
                   .child(ui::column("DebugImagesRoot")
                              .setSpacing(editor_density::kSectionSpacing)
                              .setPadding({12.0f, 12.0f})
                              .child(ui::row("DebugImagesCategoryRow")
                                         .setSpacing(editor_density::kControlSpacing)
                                         .child(ui::text("DebugImagesCategoryLabel")
                                                    .setText("Category")
                                                    .setStyleKey("text.muted")
                                                    .setVAlign(EWidgetAlignV::Center),
                                                FBoxSlotArgs{.preferredSize = {editor_density::kLabelColumn,
                                                                               editor_density::kRowHeight}})
                                         .child(std::move(category),
                                                ui::boxSlot().fillWidth().preferredSize(
                                                    {0.0f, editor_density::kToolbarHeight})))
                              .child(std::move(status))
                              .child(_contentHost, ui::boxSlot().fill()),
                          ui::contentSlot().fill()),
               ui::contentSlot().fill())
        .release());
}

void EditorDebugImagesTab::onAttached()
{
    refresh();
}

void EditorDebugImagesTab::tick(float)
{
    // Being ticked *is* being visible: the dock grafts only the selected tab into
    // a leaf, so a hidden Debug tab is detached and never reaches here. Asking on
    // every drawn tick keeps the request true while the panel is on screen and
    // lets it lapse the tick after it closes.
    _layer->requestDebugImages();
    refresh();
}

void EditorDebugImagesTab::refresh()
{
    WidgetTree* tree = getTree();
    if (!tree) {
        return;
    }
    refreshFromTree(*tree);
}

void EditorDebugImagesTab::rebuild(WidgetTree& tree)
{
    for (const auto& child : std::vector<UIElementRef>(_contentHost->getChildren())) {
        if (child && child->isAttached()) {
            tree.detach(*child);
        }
    }
    _groups.clear();
    _slots.clear();
    _groupGrid.reset();
    _slotGrid.reset();

    const auto& catalog = _layer->getDebugCatalog();
    const auto  groupIndices = debugGroupIndicesForCategory(catalog, _categoryFilter);
    const auto  slotIndices  = debugStandaloneSlotIndices(catalog, _categoryFilter);

    if (groupIndices.empty() && slotIndices.empty()) {
        auto empty = ui::border("DebugImagesEmpty")
                         .setStyleKey("panel.surface")
                         .child(ui::column("DebugImagesEmptyBody")
                                    .setPadding({16.0f, 16.0f})
                                    .setSpacing(editor_density::kRowSpacing)
                                    .child(ui::text("DebugImagesEmptyTitle")
                                               .setText("No debug images")
                                               .setStyleKey("text.header"))
                                    .child(ui::text("DebugImagesEmptyHint")
                                               .setText("This category has no grouped or standalone GPU views.")
                                               .setStyleKey("text.muted")
                                               .setWrap(true))
                                    .release(),
                                ui::contentSlot().fill())
                         .share();
        attachChild(*_contentHost, empty, {0.0f, 140.0f});
        return;
    }

    if (!groupIndices.empty()) {
        auto header = std::make_shared<UIText>("DebugImagesGroupedHeader");
        header->setText("Grouped Views");
        header->setStyleKey("text.eyebrow");
        attachChild(*_contentHost, header);
        _groupGrid = makeCardGrid("DebugGroupGrid");
        attachChild(*_contentHost, _groupGrid);
    }

    for (int groupIndex : groupIndices) {
        const auto& group     = catalog.groups[static_cast<size_t>(groupIndex)];
        const uint32_t slotCount = std::min(group.slotCount, static_cast<uint32_t>(catalog.slots.size()) - group.beginIndex);
        const uint32_t groupSize = std::max(1u, group.groupSize);
        const uint32_t groupCount = slotCount / groupSize;
        if (groupCount == 0) {
            continue;
        }

        FGroupRow row;
        row.groupIndex = groupIndex;
        auto label = std::make_shared<UIText>("DebugGroupLabel_" + std::to_string(groupIndex));
        label->setText(group.label);
        label->setStyleKey("text.eyebrow");
        row.label = label;

        std::vector<std::string> groupItems;
        groupItems.reserve(groupCount);
        for (uint32_t item = 0; item < groupCount; ++item) {
            if (item < group.itemLabels.size() && !group.itemLabels[item].empty()) {
                groupItems.push_back(group.itemLabels[item]);
            }
            else if (group.type == RenderViewportDebugCatalog::EGroupType::CubeMapMipFaces) {
                groupItems.push_back(std::format("Mip {}", item));
            }
            else {
                groupItems.push_back(std::format("Viewer {}", item));
            }
        }
        auto groupCombo = std::make_shared<UIComboBox>("DebugGroupCombo_" + std::to_string(groupIndex));
        groupCombo->setStyleKey(editorStyle(StyleKey::ComboBox));
        groupCombo->_items = std::move(groupItems);
        groupCombo->_selectedIndex = _layer->getDebugGroupSelectedIndex(groupIndex);
        groupCombo->_onSelectionChanged = [this, groupIndex](int index) {
            if (_layer) {
                _layer->setDebugGroupSelectedIndex(groupIndex, index);
            }
        };
        row.groupCombo = groupCombo;

        const uint32_t selectedGroup = static_cast<uint32_t>(std::max(0, _layer->getDebugGroupSelectedIndex(groupIndex)));
        std::vector<std::string> itemItems;
        itemItems.reserve(groupSize);
        const uint32_t slotBase = group.beginIndex + selectedGroup * groupSize;
        if (groupSize == 6 && (group.type == RenderViewportDebugCatalog::EGroupType::CubeMapFaces ||
                               group.type == RenderViewportDebugCatalog::EGroupType::CubeMapMipFaces)) {
            for (uint32_t face = 0; face < 6; ++face) {
                itemItems.emplace_back(kCubeFaces[face]);
            }
        }
        else {
            for (uint32_t offset = 0; offset < groupSize; ++offset) {
                const uint32_t slotIndex = slotBase + offset;
                itemItems.push_back(slotIndex < catalog.slots.size() ? catalog.slots[slotIndex].label
                                                                     : std::format("Slot {}", slotIndex));
            }
        }
        auto itemCombo = std::make_shared<UIComboBox>("DebugGroupItem_" + std::to_string(groupIndex));
        itemCombo->setStyleKey(editorStyle(StyleKey::ComboBox));
        itemCombo->_items = std::move(itemItems);
        itemCombo->_selectedIndex = _layer->getDebugGroupItemSlot(groupIndex, selectedGroup);
        itemCombo->_onSelectionChanged = [this, groupIndex](int index) {
            if (!_layer) {
                return;
            }
            const uint32_t current = static_cast<uint32_t>(std::max(0, _layer->getDebugGroupSelectedIndex(groupIndex)));
            _layer->setDebugGroupItemSlot(groupIndex, current, index);
        };
        row.itemCombo = itemCombo;

        auto preview = std::make_shared<UIImage>("DebugGroupPreview_" + std::to_string(groupIndex));
        row.preview = preview;

        auto body = std::make_shared<UIContainer>("DebugGroupBody_" + std::to_string(groupIndex));
        // A box container defaults to Horizontal: without this the title, both
        // control rows and the preview share one line and the combos get no width.
        body->setDirection(EWidgetBoxLayout::Vertical);
        body->setSpacing(editor_density::kRowSpacing);
        body->setPadding({editor_density::kPanelPadding, editor_density::kPanelPadding});
        auto card = ui::border("DebugGroupCard_" + std::to_string(groupIndex))
                        .setStyleKey("panel.surface")
                        .child(body, ui::contentSlot().fill())
                        .share();
        attachChild(*_groupGrid, card);
        attachChild(*body, label);
        makeLabeledControlRow(
                              *body,
                              "DebugGroupComboRow_" + std::to_string(groupIndex),
                              groupComboLabel(group.type),
                              groupCombo);
        makeLabeledControlRow(
                              *body,
                              "DebugGroupItemRow_" + std::to_string(groupIndex),
                              itemComboLabel(group.type),
                              itemCombo);
        // Fill, not a preferred size: a preferred width of 0 collapses the well to
        // zero width in the column, so every preview drew nothing. No preferred height
        // either: the well's height is the one its RT ratio asks for at the card width.
        attachFill(*body, makePreviewWell("DebugGroupPreviewWell_" + std::to_string(groupIndex), preview));
        _groups.push_back(std::move(row));
    }

    if (!slotIndices.empty()) {
        auto header = std::make_shared<UIText>("DebugImagesStandaloneHeader");
        header->setText("Standalone Views");
        header->setStyleKey("text.eyebrow");
        attachChild(*_contentHost, header);
        _slotGrid = makeCardGrid("DebugSlotGrid");
        attachChild(*_contentHost, _slotGrid);
    }

    for (int slotIndex : slotIndices) {
        FSlotRow row;
        row.slotIndex = slotIndex;
        auto label = std::make_shared<UIText>("DebugSlotLabel_" + std::to_string(slotIndex));
        label->setText(catalog.slots[static_cast<size_t>(slotIndex)].label);
        label->setStyleKey("text.eyebrow");
        row.label = label;

        auto maskRow = std::make_shared<UIContainer>("DebugSlotMask_" + std::to_string(slotIndex));
        maskRow->setDirection(EWidgetBoxLayout::Horizontal);
        maskRow->setSpacing(4.0f);

        auto preview = std::make_shared<UIImage>("DebugSlotPreview_" + std::to_string(slotIndex));
        row.preview = preview;

        auto body = std::make_shared<UIContainer>("DebugSlotBody_" + std::to_string(slotIndex));
        body->setDirection(EWidgetBoxLayout::Vertical);
        body->setSpacing(editor_density::kRowSpacing);
        body->setPadding({editor_density::kPanelPadding, editor_density::kPanelPadding});
        auto card = ui::border("DebugSlotCard_" + std::to_string(slotIndex))
                        .setStyleKey("panel.surface")
                        .child(body, ui::contentSlot().fill())
                        .share();
        attachChild(*_slotGrid, card);
        attachChild(*body, label);
        // The row takes its four switches only once it is in the tree; a child
        // attached to a parent that is not in the tree is rejected and missing.
        attachChild(*body, maskRow, {0.0f, editor_density::kToolbarHeight});
        const auto mask = _layer->getDebugChannelMask(static_cast<uint32_t>(slotIndex));
        for (int channel = 0; channel < 4; ++channel) {
            auto toggle = makeChannelToggle("DebugSlotCh_" + std::to_string(slotIndex) + "_" + kChannelNames[channel],
                                            kChannelNames[channel]);
            toggle->setSelected(mask[static_cast<size_t>(channel)]);
            toggle->onClicked.addWeakLambda(weak_from_this(), [this, slotIndex, channel]() {
                if (!_layer) {
                    return;
                }
                auto current = _layer->getDebugChannelMask(static_cast<uint32_t>(slotIndex));
                current[static_cast<size_t>(channel)] = !current[static_cast<size_t>(channel)];
                _layer->setDebugChannelMask(static_cast<uint32_t>(slotIndex), current);
            });
            row.channels[static_cast<size_t>(channel)] = toggle;
            // A fixed width keeps the four switches aligned whatever the card
            // width is; the letter itself is what sizes the control.
            attachChild(*maskRow, toggle, {editor_density::kRowHeight * 1.2f, editor_density::kRowHeight});
            if (auto* slot = maskRow->getBoxSlot(*toggle)) {
                slot->setSizeRule(EUIBoxSlotSizeRule::Auto);
            }
        }
        attachFill(*body, makePreviewWell("DebugSlotPreviewWell_" + std::to_string(slotIndex), preview));
        _slots.push_back(std::move(row));
    }
}

void EditorDebugImagesTab::bindPreview(UIImage& image, std::shared_ptr<Texture>& cache, uint32_t slotIndex)
{
    if (!_layer) {
        return;
    }
    auto texture = _layer->getDebugSlotPreviewTexture(slotIndex);
    cache = texture;
    image.setScaleMode(EImageScaleMode::Contain);
    image.setOpaqueSample(true);
    image.setTexture(texture);
    image.setResourceMissing(texture == nullptr);
}

void EditorDebugImagesTab::syncPreviews()
{
    if (!_layer) {
        return;
    }
    const auto& catalog = _layer->getDebugCatalog();
    for (auto& row : _groups) {
        if (row.groupIndex < 0 || row.groupIndex >= static_cast<int>(catalog.groups.size()) || !row.preview) {
            continue;
        }
        const auto& group = catalog.groups[static_cast<size_t>(row.groupIndex)];
        const uint32_t selectedGroup = static_cast<uint32_t>(std::max(0, _layer->getDebugGroupSelectedIndex(row.groupIndex)));
        const uint32_t selectedSlot  = static_cast<uint32_t>(std::max(0, _layer->getDebugGroupItemSlot(row.groupIndex, selectedGroup)));
        const uint32_t slotIndex     = debugGroupPreviewSlotIndex(group.beginIndex, std::max(1u, group.groupSize), selectedGroup, selectedSlot);
        row.previewSlot = slotIndex;
        if (row.groupCombo) {
            row.groupCombo->setSelectedIndex(_layer->getDebugGroupSelectedIndex(row.groupIndex), false);
        }
        if (row.itemCombo) {
            row.itemCombo->setSelectedIndex(_layer->getDebugGroupItemSlot(row.groupIndex, selectedGroup), false);
        }
        bindPreview(*row.preview, row.boundTexture, slotIndex);
    }
    for (auto& row : _slots) {
        if (row.slotIndex < 0 || !row.preview) {
            continue;
        }
        const auto mask = _layer->getDebugChannelMask(static_cast<uint32_t>(row.slotIndex));
        for (int channel = 0; channel < 4; ++channel) {
            if (row.channels[static_cast<size_t>(channel)]) {
                row.channels[static_cast<size_t>(channel)]->setSelected(mask[static_cast<size_t>(channel)]);
            }
        }
        bindPreview(*row.preview, row.boundTexture, static_cast<uint32_t>(row.slotIndex));
    }
}

void EditorDebugImagesTab::refreshFromTree(WidgetTree& tree)
{
    const auto& catalog = _layer->getDebugCatalog();
    if (_categoryCombo) {
        std::vector<std::string> items;
        items.emplace_back("All categories");
        for (const auto& category : catalog.categories) {
            items.push_back(category.label);
        }
        if (_categoryCombo->_items != items) {
            _categoryCombo->_items = std::move(items);
            _categoryCombo->setSelectedIndex(_categoryFilter < 0 ? 0 : _categoryFilter + 1, false);
        }
    }

    const auto groupIndices = debugGroupIndicesForCategory(catalog, _categoryFilter);
    const auto slotIndices  = debugStandaloneSlotIndices(catalog, _categoryFilter);
    const bool empty = groupIndices.empty() && slotIndices.empty();
    if (_statusText) {
        _statusText->setVisibility(empty ? EWidgetVisibility::Collapsed : EWidgetVisibility::Visible);
        if (!empty) {
            _statusText->setText(std::format("Groups: {}  Standalone: {}", groupIndices.size(), slotIndices.size()));
        }
    }

    std::string fingerprint = catalogFingerprint(catalog);
    fingerprint += "|cat:";
    fingerprint += std::to_string(_categoryFilter);
    for (int groupIndex : groupIndices) {
        fingerprint += "|g";
        fingerprint += std::to_string(groupIndex);
        fingerprint += ':';
        fingerprint += std::to_string(_layer->getDebugGroupSelectedIndex(groupIndex));
    }
    if (fingerprint != _structureFingerprint && _contentHost->isAttached()) {
        _structureFingerprint = std::move(fingerprint);
        rebuild(tree);
    }
    syncPreviews();
}

} // namespace ya
