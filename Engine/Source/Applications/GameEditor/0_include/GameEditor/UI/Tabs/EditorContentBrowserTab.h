#pragma once

#include "GUI/Widgets/CompoundWidget.h"
#include "GUI/Widgets/KeyedChildReconciler.h"

#include "GameEditor/FileExplorer.h"

#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace ya
{

struct EditorLayer;
struct UIElement;
struct WidgetTree;
struct UISplitPane;

/// Widget-name prefixes of the two views' entry widgets. One entry produces one
/// name, <prefix><stem> (see editorContentEntryStems); nothing else may derive a
/// second name for the same entry.
inline constexpr std::string_view kEditorContentEntryPrefix = "ContentEntry_";
inline constexpr std::string_view kEditorContentTilePrefix  = "ContentTile_";

/// One widget-name stem per entry, parallel to `entries` (listing order).
[[nodiscard]] YA_GAME_EDITOR_API std::vector<std::string> editorContentEntryStems(
    const std::vector<FileExplorer::FEntry>& entries);

/// <prefix><stem> -- the widget key (and therefore the name) of one entry.
[[nodiscard]] YA_GAME_EDITOR_API std::string editorContentEntryKey(std::string_view prefix, std::string_view stem);

/// What the grid's tiles read from the tab that owns them.
struct FEditorContentGridRowBindings
{
    std::function<std::string(const FileExplorer::FEntry&)> iconPath;
    std::function<bool(const std::filesystem::path&)>        isSelected;
    std::function<void(const std::filesystem::path&, bool)> select;
    std::function<void(const std::filesystem::path&, bool)> activate;
};

/// Materialize the tiles of one grid row for `entries[begin, begin + count)`.
/// A tile's identity is the entry it shows, not the slot it sits in: only slots
/// that still hold their entry are reused; a replaced slot is rebuilt.
YA_GAME_EDITOR_API void syncEditorContentGridRow(WidgetTree& tree,
                                                 UIElement& row,
                                                 const std::vector<FileExplorer::FEntry>& entries,
                                                 const std::vector<std::string>& stems,
                                                 size_t begin,
                                                 size_t count,
                                                 float cellW,
                                                 float rowH,
                                                 float thumbnailSize,
                                                 const FEditorContentGridRowBindings& bindings);

/// Retained Content Browser tab. FileExplorer owns mount/directory/filter
/// state; this tab is the WidgetTree view (keyed rows + visible window).
class EditorContentBrowserTab : public UICompoundWidget
{
  public:
    explicit EditorContentBrowserTab(EditorLayer& layer);

    void onAttached() override;
    void tick(float deltaSeconds) override;

  protected:
    void construct() override;

  private:
    EditorLayer* _layer = nullptr;

    std::shared_ptr<class FileExplorer> _explorer;
    std::shared_ptr<struct UIText> _pathText;
    std::shared_ptr<struct UITextField> _searchField;
    std::shared_ptr<struct UISelectableRow> _listModeToggle;
    std::shared_ptr<struct UISelectableRow> _gridModeToggle;
    std::shared_ptr<struct UIContainer> _mountList;
    std::shared_ptr<struct UIContainer> _entryList;
    std::shared_ptr<struct UIContainer> _entryRows;
    std::shared_ptr<struct UISizeBox> _entryLeading;
    std::shared_ptr<struct UISizeBox> _entryTrailing;
    std::shared_ptr<struct UIScrollViewport> _entryScroll;
    std::shared_ptr<UISplitPane> _bodySplit;
    std::unique_ptr<UIKeyedChildReconciler> _mountReconciler;
    std::unique_ptr<UIKeyedChildReconciler> _entryReconciler;
    uint64_t _explorerGeneration = 0;
    std::string _selectedFingerprint;
    float _entryScrollOffset = 0.0f;
    float _entryViewportHeight = 0.0f;
    float _entryViewportWidth = 0.0f;
    int _entryViewportWidthPx = -1;
    int _entryViewportHeightPx = -1;
    int _entryScrollOffsetPx = -1;
    int _gridColumnCount = 0;
    bool _bRowsDirty = true;
    bool _bSelectionDirty = false;
    bool _bSplitRatioFromConfig = false;
    FileExplorer::ViewMode _reconciledViewMode = FileExplorer::ViewMode::List;

    void refresh();
    void refreshFromTree(WidgetTree& tree);
    void rebuildRows(WidgetTree& tree);
    void applySelection();
    void selectMount(const std::string& itemId);
    void selectItem(const std::filesystem::path& path, bool bIsDirectory);
    void activateItem(const std::filesystem::path& path, bool bIsDirectory);
    void setViewMode(FileExplorer::ViewMode mode);
    [[nodiscard]] std::string entryIconPath(const FileExplorer::FEntry& entry) const;
};

} // namespace ya
