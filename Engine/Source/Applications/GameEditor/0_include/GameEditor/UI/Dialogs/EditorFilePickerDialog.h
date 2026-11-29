#pragma once

#include "Core/Api.h"
#include "GameEditor/FileExplorer.h"
#include "GameEditor/UI/Dialogs/EditorFilePicker.h"

#include "GUI/Widgets/KeyedChildReconciler.h"

#include <memory>
#include <string>

namespace ya
{

struct UIButton;
struct UIContainer;
struct UIBorder;
struct UIPopupOverlay;
struct UIText;
struct UITextField;
struct WidgetTree;

/// Retained file/directory/save-as dialog. EditorSurface hosts it but does not
/// own the overlay, explorer, or keyed mount/entry rows: it opens and closes
/// this dialog and nothing more. The per-frame refresh is this dialog's own,
/// driven by the tree's tick while it is open, so there is no public "sync me"
/// for a shell to call.
class YA_GAME_EDITOR_API EditorFilePickerDialog
{
  public:
    void open(WidgetTree& tree, FEditorFilePickerRequest request);
    void close();
    void reset();

    [[nodiscard]] bool isOpen() const;
    void selectPath(const std::filesystem::path& path);
    void setSaveAsName(std::string name);
    bool confirm();

  private:
    /// Rebuild the visible rows/status for the current explorer state. Called
    /// from this dialog's own tree-tick, never by a shell.
    void sync(WidgetTree& tree);

    FEditorFilePickerRequest _request;
    std::shared_ptr<FileExplorer> _explorer;
    std::shared_ptr<UIPopupOverlay> _overlay;
    std::shared_ptr<UIBorder> _panel;
    std::shared_ptr<UIText> _pathText;
    std::shared_ptr<UIText> _previewText;
    std::shared_ptr<UITextField> _nameField;
    std::shared_ptr<UIButton> _confirmButton;
    std::shared_ptr<UIContainer> _mountList;
    std::shared_ptr<UIContainer> _entryList;
    std::unique_ptr<UIKeyedChildReconciler> _mountReconciler;
    std::unique_ptr<UIKeyedChildReconciler> _entryReconciler;
    std::string _fingerprint;
    bool _bRowsDirty = true;

    [[nodiscard]] bool isSaveAs() const { return !_request.saveAsExtension.empty(); }
    void rebuildRows(WidgetTree& tree);
    void selectMount(const std::string& itemId);
    void selectItem(const std::filesystem::path& path);
    void activateItem(const std::filesystem::path& path, bool bIsDirectory);
    [[nodiscard]] std::filesystem::path targetDirectory() const;
    [[nodiscard]] bool canConfirm() const;
    [[nodiscard]] std::string composePickedPath() const;
};
} // namespace ya
