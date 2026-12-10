#include "GameEditor/UI/Tabs/EditorContentBrowserTab.h"
#include "GameEditor/Localization/EditorLocalization.h"
#include "GameEditor/UI/Shell/EditorListRows.h"

#include "Core/Os/Os.h"
#include "Core/System/PathUtils.h"
#include "Core/System/VirtualFileSystem.h"
#include "GameEditor/UI/Dialogs/EditorNamePrompt.h"
#include "GUI/Declarative/Build.h"
#include "GUI/Layout/UILayout.h"
#include "GUI/Widgets/Controls/Button.h"
#include "GUI/Widgets/Controls/Container.h"
#include "GUI/Widgets/Controls/ScrollViewport.h"
#include "GUI/Widgets/Controls/SelectableRow.h"
#include "GUI/Widgets/Controls/SizeBox.h"
#include "GUI/Widgets/Controls/SplitPane.h"
#include "GUI/Widgets/Controls/Text.h"
#include "GUI/Widgets/Controls/TextField.h"
#include "GUI/Widgets/KeyedChildReconciler.h"
#include "GUI/Widgets/KeyedVisibleWindow.h"
#include "GUI/Widgets/UIElement.h"
#include "GUI/Widgets/WidgetTree.h"
#include "GameEditor/EditorLayer.h"
#include "GameEditor/FileExplorer.h"
#include "GameEditor/UI/Shell/EditorContentOpenerRegistry.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <string_view>
#include <unordered_map>

namespace ya
{

std::vector<std::string> editorContentEntryStems(const std::vector<FileExplorer::FEntry>& entries)
{
    std::vector<std::string> stems;
    stems.reserve(entries.size());
    std::unordered_map<std::string, size_t> occurrences;
    for (const FileExplorer::FEntry& entry : entries) {
        const size_t ordinal = occurrences[entry.name]++;
        stems.push_back(ordinal == 0 ? entry.name : std::format("{}#{}", entry.name, ordinal + 1));
    }
    return stems;
}

std::string editorContentEntryKey(std::string_view prefix, std::string_view stem)
{
    std::string key(prefix);
    key += stem;
    return key;
}

void syncEditorContentGridRow(WidgetTree& tree,
                              UIElement& row,
                              const std::vector<FileExplorer::FEntry>& entries,
                              const std::vector<std::string>& stems,
                              size_t begin,
                              size_t count,
                              float cellW,
                              float rowH,
                              float thumbnailSize,
                              const FEditorContentGridRowBindings& bindings)
{
    auto* box = dynamic_cast<UIContainer*>(&row);
    if (!box) {
        YA_CORE_ERROR("EditorContentBrowserTab: grid row '{}' is not a UIContainer", row._name);
        return;
    }
    if (begin > entries.size() || count > entries.size() - begin || stems.size() != entries.size()) {
        YA_CORE_ERROR("EditorContentBrowserTab: grid row '{}' asks for {} entries at {}", row._name, count, begin);
        return;
    }

    const FChildSlotInitializer tileSlot = [cellW, rowH](UIElement&, UISlot& edge) {
        if (auto* slot = edge.as<UIBoxSlot>()) {
            slot->setPreferredSize({cellW, rowH});
        }
    };

    // Reuse a slot only while it still holds the entry at that position. A slot
    // the listing replaced is rebuilt, so the widget name -- what every name
    // lookup resolves -- follows the entry displayed in it.
    const size_t existingSlots = box->getChildren().size();
    bool         bRebuildSlots = existingSlots > count;
    for (size_t i = 0; !bRebuildSlots && i < count && i < existingSlots; ++i) {
        const UIElement& tile = *box->getChildren()[i];
        const std::string& identity = tile._stableKey.empty() ? tile._name : tile._stableKey;
        bRebuildSlots = identity != editorContentEntryKey(kEditorContentTilePrefix, stems[begin + i]);
    }
    if (bRebuildSlots) {
        box->detachAllChildren();
    }
    while (box->getChildren().size() < count) {
        const size_t index = begin + box->getChildren().size();
        const FileExplorer::FEntry& entry = entries[index];
        auto tile = contentTile(editorContentEntryKey(kEditorContentTilePrefix, stems[index]),
                                entry.name,
                                entry.name,
                                {},
                                {})
                        .release();
        (void)tree.attach(*box, tile, tileSlot);
    }
    for (size_t i = 0; i < count; ++i) {
        const size_t index = begin + i;
        const FileExplorer::FEntry& entry = entries[index];
        const std::filesystem::path path = entry.path;
        const bool bDir = entry.bIsDirectory;
        UIElement& tile = *box->getChildren()[i];
        updateContentTile(tile,
                          entry.name,
                          entry.name,
                          bindings.isSelected(path),
                          [select = bindings.select, path, bDir](const std::string&) { select(path, bDir); },
                          [activate = bindings.activate, path, bDir](const std::string&) { activate(path, bDir); },
                          bindings.iconPath(entry),
                          thumbnailSize);
        if (UISlot* slot = box->getSlotForChild(tile)) {
            if (auto* boxSlot = slot->as<UIBoxSlot>()) {
                boxSlot->setPreferredSize({cellW, rowH});
            }
        }
    }
}

EditorContentBrowserTab::EditorContentBrowserTab(EditorLayer& layer)
    : UICompoundWidget("ContentBrowserRoot", "panel.canvas")
    , _layer(&layer)
{
    enableTick();
}

void EditorContentBrowserTab::construct()
{
    _explorer = std::make_shared<FileExplorer>();
    _explorer->setConfigScope("editorContentBrowser");
    _explorer->initFromVFS();
    _explorer->setFilterMode(FileExplorer::FilterMode::Both);
    _explorer->setSelectionMode(FileExplorer::SelectionMode::File);
    _explorer->setLeftPanelWidth(180.0f);

    auto pathText = ui::text("ContentPath")
                         .setStyleKey("text.small")
                         .setVAlign(EWidgetAlignV::Center);
    _pathText = pathText.share();

    _mountList = ui::column("ContentMounts").setSpacing(kEditorListRowSpacing).share();
    auto entryLeading = ui::sizeBox("ContentEntryLeading");
    _entryLeading = entryLeading.share();
    auto entryRows = ui::column("ContentEntryRows").setSpacing(kEditorListRowSpacing);
    _entryRows = entryRows.share();
    auto entryTrailing = ui::sizeBox("ContentEntryTrailing");
    _entryTrailing = entryTrailing.share();
    _entryList = ui::column("ContentEntries")
                     .setSpacing(0.0f)
                     .child(std::move(entryLeading))
                     .child(std::move(entryRows))
                     .child(std::move(entryTrailing))
                     .share();
    _mountReconciler.reset();
    _entryReconciler.reset();
    _entryScrollOffset = 0.0f;
    _entryViewportHeight = 0.0f;

    auto backButton = ui::button("ContentBack")
                          .setOnClick([this]() { (void)_explorer->navigateBack(); })
                          .child(ui::text("ContentBack_Label")
                                     .localize("editor.content.back", "< Back")
                                     .setStyleKey(editorStyle(StyleKey::Text))
                                     .setHAlign(EWidgetAlignH::Center)
                                     .setVAlign(EWidgetAlignV::Center));

    auto searchField = ui::textField("ContentSearch")
                           .setStyleKey(editorStyle(StyleKey::TextField))
                           .setOnTextChanged([this](const std::string& text) {
                               _explorer->setSearchText(text);
                               _bRowsDirty = true;
                           });
    _searchField = searchField.share();

    auto listToggle = ui::selectableRow("ContentViewList")
                          .setItemId("list")
                          .setContentPadding(FMargin{6.0f, 0.0f, 6.0f, 0.0f})
                          .setOnSelect([this](const std::string&) {
                              setViewMode(FileExplorer::ViewMode::List);
                          })
                          .child(ui::text("ContentViewList_Label")
                                     .localize("editor.content.list", "List")
                                     .setStyleKey(editorStyle(StyleKey::Text))
                                     .setHAlign(EWidgetAlignH::Center)
                                     .setVAlign(EWidgetAlignV::Center),
                                 ui::contentSlot().fill());
    _listModeToggle = listToggle.share();

    auto gridToggle = ui::selectableRow("ContentViewGrid")
                          .setItemId("grid")
                          .setContentPadding(FMargin{6.0f, 0.0f, 6.0f, 0.0f})
                          .setOnSelect([this](const std::string&) {
                              setViewMode(FileExplorer::ViewMode::Icon);
                          })
                          .child(ui::text("ContentViewGrid_Label")
                                     .localize("editor.content.grid", "Grid")
                                     .setStyleKey(editorStyle(StyleKey::Text))
                                     .setHAlign(EWidgetAlignH::Center)
                                     .setVAlign(EWidgetAlignV::Center),
                                 ui::contentSlot().fill());
    _gridModeToggle = gridToggle.share();

    EditorLayer* layer = _layer;
    auto newUI = labeledButton("ContentNewGameUI", "editor.content.new_ui", "New UI").setOnClick([this, layer]() {
        if (!layer) {
            return;
        }
        std::string directory = projectContentSpelling("UI");
        if (VirtualFileSystem* vfs = VirtualFileSystem::get()) {
            const std::string mapped = vfs->toVfsPath(_explorer->getCurrentDirectory().generic_string());
            if (!mapped.empty()) {
                directory = mapped;
            }
        }
        layer->requestName({
            .title   = "New Game UI",
            .label   = "Name",
            .initial = "Panel",
            .onConfirm = [layer, directory](std::string name) {
                (void)layer->createAndMountGameUIAt(directory, std::move(name));
            },
        });
    });
    auto newScript = labeledButton("ContentNewUIScript", "editor.content.new_script", "New Script").setOnClick([this, layer]() {
        if (!layer) {
            return;
        }
        std::string directory = projectContentSpelling("UI");
        if (VirtualFileSystem* vfs = VirtualFileSystem::get()) {
            const std::string mapped = vfs->toVfsPath(_explorer->getCurrentDirectory().generic_string());
            if (!mapped.empty()) {
                directory = mapped;
            }
        }
        layer->requestName({
            .title   = "New UI Script",
            .label   = "Name",
            .initial = "Widget",
            .onConfirm = [layer, directory](std::string name) {
                (void)layer->createUiScript(directory, std::move(name));
            },
        });
    });

    auto header = ui::row("ContentBrowser.ContainerHeader", "Header")
                      .setSpacing(6.0f)
                      .child(std::move(backButton), ui::boxSlot().preferredSize({52.0f, 22.0f}))
                      .child(std::move(newUI), ui::boxSlot().preferredSize({64.0f, 22.0f}))
                      .child(std::move(newScript), ui::boxSlot().preferredSize({80.0f, 22.0f}))
                      .child(std::move(pathText))
                      .child(std::move(listToggle), ui::boxSlot().preferredSize({44.0f, 22.0f}))
                      .child(std::move(gridToggle), ui::boxSlot().preferredSize({44.0f, 22.0f}))
                      .child(std::move(searchField), ui::boxSlot().preferredSize({160.0f, 24.0f}));

    auto mountScroll = ui::scroll("ContentMountScroll").child(_mountList, ui::contentSlot().fill());
    auto entryScroll = ui::scroll("ContentEntryScroll").child(_entryList, ui::contentSlot().fill());
    _entryScroll = entryScroll.share();
    auto body = ui::splitPane("ContentBody")
                    .setOrientation(ESplitOrientation::Vertical)
                    .setSplitRatio(0.22f)
                    .setMinFirstExtent(120.0f)
                    .setMinSecondExtent(180.0f)
                    .child(std::move(mountScroll))
                    .child(std::move(entryScroll));
    _bodySplit = body.share();
    _bodySplit->setSplitRatioChangedCallback([this](float ratio) {
        const float total = _bodySplit->getLayoutRect().extent.x;
        if (total > 1.0f) {
            _explorer->setLeftPanelWidth(ratio * total);
            _explorer->saveConfig();
        }
    });

    auto root = ui::column("ContentBrowserInner")
                    .setSpacing(2.0f)
                    .setPadding({4.0f, 4.0f})
                    .child(std::move(header), ui::boxSlot().preferredSize({0.0f, 28.0f}))
                    .child(std::move(body), ui::boxSlot().fill());
    addDetachedChild(root.release());
}

void EditorContentBrowserTab::onAttached()
{
    refresh();
}

void EditorContentBrowserTab::tick(float)
{
    refresh();
}

void EditorContentBrowserTab::refresh()
{
    refreshFromTree(*getTree());
}

void EditorContentBrowserTab::refreshFromTree(WidgetTree& tree)
{
    if (_layer) {
        const std::string pending = _layer->consumePendingContentReveal();
        if (!pending.empty()) {
            if (auto* vfs = VirtualFileSystem::get()) {
                _explorer->setSelectedPath(vfs->translatePath(pending));
            }
        }
    }

    const uint64_t generation = _explorer->contentGeneration();
    if (generation != _explorerGeneration) {
        _explorerGeneration = generation;
        _bRowsDirty = true;
        _entryScroll->setScrollOffset(0.0f);
        _entryScrollOffset = 0.0f;
        _entryScrollOffsetPx = 0;
    }

    std::string selectedFingerprint;
    for (const auto& selected : _explorer->getSelectedPaths()) {
        selectedFingerprint += selected.string();
        selectedFingerprint.push_back('\n');
    }
    if (selectedFingerprint != _selectedFingerprint) {
        _selectedFingerprint = selectedFingerprint;
        if (!_bRowsDirty) {
            _bSelectionDirty = true;
        }
    }

    if (_entryScroll->isAttached()) {
        const float offset = _entryScroll->getScrollOffset();
        const float viewportHeight = _entryScroll->getLayoutRect().extent.y;
        const float viewportWidth = _entryScroll->getLayoutRect().extent.x;
        const int offsetPx = static_cast<int>(std::lround(offset));
        const int heightPx = std::max(0, static_cast<int>(std::lround(viewportHeight)));
        const int widthPx = std::max(0, static_cast<int>(std::lround(viewportWidth)));
        if (offsetPx != _entryScrollOffsetPx || heightPx != _entryViewportHeightPx ||
            widthPx != _entryViewportWidthPx) {
            _entryScrollOffset = offset;
            _entryViewportHeight = viewportHeight;
            _entryViewportWidth = viewportWidth;
            _entryScrollOffsetPx = offsetPx;
            _entryViewportHeightPx = heightPx;
            _entryViewportWidthPx = widthPx;
            _bRowsDirty = true;
        }
    }
    if (_bRowsDirty && _mountList->isAttached() && _entryList->isAttached() && _entryRows->isAttached()) {
        rebuildRows(tree);
        _bRowsDirty = false;
        _bSelectionDirty = false;
    }
    else if (_bSelectionDirty) {
        applySelection();
        _bSelectionDirty = false;
    }
    if (!_bSplitRatioFromConfig) {
        const float total = _bodySplit->getLayoutRect().extent.x;
        if (total > 1.0f) {
            const float left = _explorer->getLeftPanelWidth();
            _bodySplit->setSplitRatio(std::clamp(left / total, 0.08f, 0.6f));
            _bSplitRatioFromConfig = true;
        }
    }
    if (tree.getFocused() != _searchField.get()) {
        _searchField->setText(_explorer->getSearchText());
    }
    _listModeToggle->setSelected(_explorer->getViewMode() == FileExplorer::ViewMode::List);
    _gridModeToggle->setSelected(_explorer->getViewMode() == FileExplorer::ViewMode::Icon);
}

void EditorContentBrowserTab::rebuildRows(WidgetTree& tree)
{
    const FileExplorer::MountPoint* active = _explorer->getActiveMountPoint();
    const std::filesystem::path selectedPath = _explorer->getSelectedPath();
    std::vector<FileExplorer::FEntry> entries;
    _explorer->collectEntries(entries);

    if (!_mountReconciler) {
        _mountReconciler = std::make_unique<UIKeyedChildReconciler>(
            tree, *_mountList, makeContentRowFactory());
    }

    const FileExplorer::ViewMode viewMode = _explorer->getViewMode();
    if (!_entryReconciler || viewMode != _reconciledViewMode) {
        if (_entryReconciler) {
           (void)_entryReconciler->reconcile({});
        }
        _reconciledViewMode = viewMode;
        _entryReconciler = std::make_unique<UIKeyedChildReconciler>(
            tree,
            *_entryRows,
            viewMode == FileExplorer::ViewMode::Icon ? makeContentGridRowFactory()
                                                     : makeContentRowFactory());
    }

    std::vector<std::string> mountKeys;
    mountKeys.reserve(_explorer->getMountPoints().size());
    for (const auto& mp : _explorer->getMountPoints()) {
        mountKeys.push_back("ContentMount_" + mp.name);
    }
   (void)_mountReconciler->reconcile(
        mountKeys,
        [this, active](UIElement& child, const std::string&, size_t index) {
            const auto& mp = _explorer->getMountPoints()[index];
            // Mounts are tabs, not assets: a single click switches. The open
            // action repeats the switch, so a double click is harmless.
            updateContentRow(child,
                             mp.name,
                             mp.name,
                             active != nullptr && active->name == mp.name,
                             [this](const std::string& itemId) { selectMount(itemId); },
                             [this](const std::string& itemId) { selectMount(itemId); },
                             true);
        },
        bindEditorListRowSlot);

    // One entry -> one widget name. The listing names its entries once, here, so
    // both views read the same mapping and nothing derives a second name later.
    const std::vector<std::string> entryStems = editorContentEntryStems(entries);
    const FEditorContentGridRowBindings tileBindings{
        .iconPath   = [this](const FileExplorer::FEntry& entry) { return entryIconPath(entry); },
        .isSelected = [this](const std::filesystem::path& path) { return _explorer->isPathSelected(path); },
        .select     = [this](const std::filesystem::path& path, bool bDir) { selectItem(path, bDir); },
        .activate   = [this](const std::filesystem::path& path, bool bDir) { activateItem(path, bDir); },
    };

    std::vector<std::string> entryKeys;
    FKeyedVisibleWindow window;
    const float thumbnailSize = _explorer->getThumbnailSize();
    const float pad = std::max(8.0f, _explorer->getPadding() * 0.5f);
    const float rowH = editorGridRowHeight(thumbnailSize);
    const float cellW = thumbnailSize + pad;
    constexpr float kGridScrollbarGutter = 14.0f;
    const float gridWidth = std::max(1.0f, _entryViewportWidth - kGridScrollbarGutter);
    const int cols = std::max(1, static_cast<int>(std::floor(gridWidth / std::max(cellW, 1.0f))));
    _gridColumnCount = cols;

    if (viewMode == FileExplorer::ViewMode::Icon) {
        const size_t rowCount = entries.empty() ? 0
                                                : (entries.size() + static_cast<size_t>(cols) - 1) /
                                                      static_cast<size_t>(cols);
        entryKeys.reserve(rowCount);
        for (size_t row = 0; row < rowCount; ++row) {
            entryKeys.push_back("ContentGridRow_" + std::to_string(row));
        }
        window = computeKeyedVisibleWindow(entryKeys.size(),
                                           rowH,
                                           kEditorListRowSpacing,
                                           _entryViewportHeight,
                                           _entryScrollOffset,
                                           kEditorListOverscan);
    }
    else {
        entryKeys.reserve(entries.size());
        for (const std::string& stem : entryStems) {
            entryKeys.push_back(editorContentEntryKey(kEditorContentEntryPrefix, stem));
        }
        window = computeKeyedVisibleWindow(entryKeys.size(),
                                           kEditorListRowHeight,
                                           kEditorListRowSpacing,
                                           _entryViewportHeight,
                                           _entryScrollOffset,
                                           kEditorListOverscan);
    }
    _entryLeading->setHeightOverride(window.leadingExtent);
    _entryTrailing->setHeightOverride(window.trailingExtent);
    const std::vector<std::string> visibleKeys = sliceKeyedVisibleWindow(entryKeys, window);
    if (viewMode == FileExplorer::ViewMode::Icon) {
       (void)_entryReconciler->reconcile(
            visibleKeys,
            [&tree, &entries, &entryStems, &tileBindings, window, cols, cellW, rowH, thumbnailSize](
                UIElement& child, const std::string&, size_t index) {
                const size_t rowIndex = window.first + index;
                const size_t begin = rowIndex * static_cast<size_t>(cols);
                const size_t remaining = begin < entries.size() ? entries.size() - begin : 0;
                const size_t count = std::min(remaining, static_cast<size_t>(cols));
                syncEditorContentGridRow(
                    tree, child, entries, entryStems, begin, count, cellW, rowH, thumbnailSize, tileBindings);
            },
            [rowH](UISlot& slot, const std::string&, size_t) {
                if (auto* box = slot.as<UIBoxSlot>()) {
                    box->setPreferredSize({0.0f, rowH});
                }
            });
    }
    else {
        (void)_entryReconciler->reconcile(
            visibleKeys,
            [this, &entries, window](UIElement& child, const std::string&, size_t index) {
                const size_t itemIndex = window.first + index;
                const auto& entry = entries[itemIndex];
                const std::filesystem::path path = entry.path;
                const bool bDir = entry.bIsDirectory;
                updateContentRow(child,
                                 bDir ? entry.name + "/" : entry.name,
                                 entry.name,
                                 _explorer->isPathSelected(path),
                                 [this, path, bDir](const std::string&) { selectItem(path, bDir); },
                                 [this, path, bDir](const std::string&) { activateItem(path, bDir); },
                                 bDir);
            },
            bindEditorListRowSlot);
    }

    std::string pathText = _explorer->getCurrentDirectory().string();
    if (active) {
        pathText = active->name + ": " + pathText;
    }
    _pathText->setText(pathText);
}

void EditorContentBrowserTab::selectMount(const std::string& itemId)
{
    for (const auto& candidate : _explorer->getMountPoints()) {
        if (candidate.name == itemId) {
            _explorer->selectMountPoint(candidate);
            break;
        }
    }
}

void EditorContentBrowserTab::selectItem(const std::filesystem::path& path, bool bIsDirectory)
{
    const uint32_t mod    = Os::queryKeyModState();
    const bool     bMulti = (mod & EKeyMod::Ctrl) != 0 || (mod & EKeyMod::Gui) != 0;
    const bool     bRange = (mod & EKeyMod::Shift) != 0;
    if (bMulti || bRange) {
        _explorer->applySelectionGesture(path, bMulti, bRange);
    }
    else {
        _explorer->setSelectedPath(path);
    }
    _bSelectionDirty = true;
    if (bIsDirectory) {
        return;
    }

    std::string assetPath = path_utils::pathToUtf8String(path);
    if (VirtualFileSystem* vfs = VirtualFileSystem::get()) {
        assetPath = vfs->toVfsPath(assetPath);
    }
    // Selecting an asset the inspector has a view for hands it over; audio lands
    // on the inspector's Play/Stop audition, a texture on its preview.
    if (isEditorInspectableAssetPath(assetPath)) {
        _layer->inspectAsset(assetPath);
    }
}

void EditorContentBrowserTab::activateItem(const std::filesystem::path& path, bool bIsDirectory)
{
    if (bIsDirectory) {
        (void)_explorer->navigateInto(path);
        return;
    }
    selectItem(path, false);
    std::string utf8Path = path_utils::pathToUtf8String(path);
    if (const EditorContentOpener* opener = EditorContentOpenerRegistry::get().openerForPath(utf8Path)) {
        (*opener)(*_layer, std::move(utf8Path));
    }
}

void EditorContentBrowserTab::setViewMode(FileExplorer::ViewMode mode)
{
    if (_explorer->getViewMode() == mode) {
        return;
    }
    _explorer->setViewMode(mode);
    _explorer->saveConfig();
    _bRowsDirty = true;
}

std::string EditorContentBrowserTab::entryIconPath(const FileExplorer::FEntry& entry) const
{
    if (entry.bIsDirectory) {
        return editor_icons::kFolder;
    }
    std::string assetPath = path_utils::pathToUtf8String(entry.path);
    if (VirtualFileSystem* vfs = VirtualFileSystem::get()) {
        assetPath = vfs->toVfsPath(assetPath);
    }
    if (isEditorTexturePath(assetPath)) {
        return assetPath;
    }
    return editor_icons::kFile;
}

void EditorContentBrowserTab::applySelection()
{
    const FileExplorer::MountPoint* active = _explorer->getActiveMountPoint();

    for (const auto& child : _mountList->getChildren()) {
        auto* row = dynamic_cast<UISelectableRow*>(child.get());
        if (!row) {
            continue;
        }
        row->setSelected(active != nullptr && row->_itemId == active->name);
    }

    const auto bNameSelected = [this](const std::string& name) {
        if (name.empty()) {
            return false;
        }
        return _explorer->isPathSelected(_explorer->getCurrentDirectory() / name);
    };

    if (_explorer->getViewMode() == FileExplorer::ViewMode::Icon) {
        for (const auto& row : _entryRows->getChildren()) {
            if (!row) {
                continue;
            }
            for (const auto& tile : row->getChildren()) {
                auto* selectable = dynamic_cast<UISelectableRow*>(tile.get());
                if (!selectable) {
                    continue;
                }
                selectable->setSelected(bNameSelected(selectable->_itemId));
            }
        }
        return;
    }

    for (const auto& child : _entryRows->getChildren()) {
        auto* row = dynamic_cast<UISelectableRow*>(child.get());
        if (!row) {
            continue;
        }
        row->setSelected(bNameSelected(row->_itemId));
    }
}

} // namespace ya
