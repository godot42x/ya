#pragma once

#include "Audio/AudioAssetRef.h"
#include "Core/Common/AssetRef.h"
#include "Core/Common/AssetTypeRegistry.h"
#include "Core/Log.h"
#include "GUI/Declarative/Build.h"
#include "GUI/Layout/UILayoutTypes.h"
#include "GUI/Widgets/Controls/Image.h"
#include "GUI/Widgets/Controls/SelectableRow.h"
#include "GUI/Widgets/Controls/Text.h"
#include "GUI/Widgets/KeyedChildReconciler.h"
#include "GUI/Tooling/EditorTheme.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace ya
{

inline constexpr float kEditorListRowHeight = editor_density::kListRowHeight;
inline constexpr float kEditorListRowSpacing = 2.0f;
inline constexpr size_t kEditorListOverscan = 2;

/// The asset type the registry has for a content path, or null when no type claims
/// its extension. Every classification below starts here: the type that owns a format
/// declares its extensions (TextureRef, AudioAssetRef, ...), so the editor carries no
/// second list of them that can drift away from the type.
[[nodiscard]] inline std::optional<AssetTypeDesc> editorAssetTypeForPath(std::string_view value)
{
    return AssetTypeRegistry::get().findByPath(std::string(value));
}

/// Which view the Asset Inspector shows for an asset. The set of views is this tab's
/// own list; the asset type each one answers for comes from the registry.
enum class EEditorAssetInspectorView : uint8_t
{
    None,
    Texture,
    Audio,
};

[[nodiscard]] inline EEditorAssetInspectorView editorAssetInspectorViewForPath(std::string_view value)
{
    const std::optional<AssetTypeDesc> type = editorAssetTypeForPath(value);
    if (!type) {
        return EEditorAssetInspectorView::None;
    }
    if (type->refType == type_index_v<TextureRef>) {
        return EEditorAssetInspectorView::Texture;
    }
    if (type->refType == type_index_v<AudioAssetRef>) {
        return EEditorAssetInspectorView::Audio;
    }
    return EEditorAssetInspectorView::None;
}

/// A texture the browser shows its own preview instead of the generic file icon for.
[[nodiscard]] inline bool isEditorTexturePath(std::string_view value)
{
    return editorAssetInspectorViewForPath(value) == EEditorAssetInspectorView::Texture;
}

/// An audio asset the Asset Inspector can audition.
[[nodiscard]] inline bool isEditorAudioPath(std::string_view value)
{
    return editorAssetInspectorViewForPath(value) == EEditorAssetInspectorView::Audio;
}

/// A content-browser file the Asset Inspector has a view for, and therefore the
/// one predicate the browser selects on. Which view it gets is the tab's
/// business (audio auditions, a texture previews); this only answers whether the
/// selection is worth handing over at all.
[[nodiscard]] inline bool isEditorInspectableAssetPath(std::string_view value)
{
    return editorAssetInspectorViewForPath(value) != EEditorAssetInspectorView::None;
}

[[nodiscard]] inline float editorGridRowHeight(float thumbnailSize)
{
    return thumbnailSize + 12.0f + editor_density::kGridLabelHeight;
}

/// Asset rows report the double-click gesture as the ONLY open signal: a
/// single click selects and never navigates out from under the pointer (the
/// imgui-browser habit). `_onActivate` is deliberately left unwired -- it is
/// the row's single-click/keyboard default and belongs to menu-style rows.
inline ui::UISelectableRowWidgetBuilder contentRow(const std::string& key,
                                                   const std::string& label,
                                                   const std::string& itemId,
                                                   std::function<void(const std::string&)> onSelect,
                                                   std::function<void(const std::string&)> onOpen)
{
    return ui::selectableRow(key)
        .setItemId(itemId)
        .setContentPadding(FMargin{6.0f, 0.0f, 0.0f, 0.0f})
        .setOnSelect(std::move(onSelect))
        .setOnDoubleClick(std::move(onOpen))
        .child(ui::row(key + "_Content")
                   .setSpacing(editor_density::kControlSpacing)
                   .child(ui::image(key + "_Icon").setAssetPath(editor_icons::kFile),
                          ui::boxSlot().preferredSize({editor_density::kListIconSize,
                                                       editor_density::kListIconSize}))
                   .child(ui::text(key + "_Label")
                              .setText(label)
                              .setStyleKey(editorStyle(StyleKey::Text))
                              .setVAlign(EWidgetAlignV::Center)));
}

inline UIImage* contentRowIcon(UIElement& row)
{
    if (row.getChildren().empty()) {
        return nullptr;
    }
    UIElement* content = row.getChildren().front().get();
    for (const auto& child : content->getChildren()) {
        if (auto* image = dynamic_cast<UIImage*>(child.get())) {
            return image;
        }
    }
    return nullptr;
}

inline UIText* contentRowLabel(UIElement& row)
{
    if (row.getChildren().empty()) {
        return nullptr;
    }
    UIElement* content = row.getChildren().front().get();
    for (const auto& child : content->getChildren()) {
        if (auto* text = dynamic_cast<UIText*>(child.get())) {
            return text;
        }
    }
    return nullptr;
}

inline void updateContentRow(UIElement& child,
                             const std::string& label,
                             const std::string& itemId,
                             bool selected,
                             std::function<void(const std::string&)> onSelect,
                             std::function<void(const std::string&)> onOpen,
                             bool bDirectory = false)
{
    auto* row = dynamic_cast<UISelectableRow*>(&child);
    if (!row) {
        YA_CORE_ERROR("EditorListRows: keyed content row '{}' is not a UISelectableRow", child._name);
        return;
    }
    // A keyed reconciler reuses widgets across scroll windows; the row's
    // transient pointer state belongs to the OLD item, so a rebind drops it
    // (otherwise the recycled row keeps painting hover/press).
    if (row->_itemId != itemId) {
        row->clearTransientInputState();
    }
    row->_itemId = itemId;
    row->setSelected(selected);
    row->_onSelect = std::move(onSelect);
    // Open is a double-click gesture only: `_onActivate` stays unwired so a
    // single click can never navigate.
    row->_onDoubleClick = std::move(onOpen);
    row->_onActivate    = nullptr;
    if (UIText* text = contentRowLabel(*row)) {
        text->setText(label);
    }
    if (UIImage* icon = contentRowIcon(*row)) {
        icon->setAssetPath(bDirectory ? editor_icons::kFolder : editor_icons::kFile);
    }
}

inline ui::UISelectableRowWidgetBuilder contentTile(const std::string& key,
                                                   const std::string& label,
                                                   const std::string& itemId,
                                                   std::function<void(const std::string&)> onSelect,
                                                   std::function<void(const std::string&)> onOpen)
{
    return ui::selectableRow(key)
        .setItemId(itemId)
        .setContentPadding(FMargin{4.0f, 4.0f, 4.0f, 4.0f})
        .setOnSelect(std::move(onSelect))
        .setOnDoubleClick(std::move(onOpen))
        .child(ui::column(key + "_Content")
                   .setSpacing(4.0f)
                   .child(ui::image(key + "_Icon").setAssetPath(editor_icons::kFile),
                          ui::boxSlot().preferredSize({editor_density::kGridThumbSize,
                                                       editor_density::kGridThumbSize}))
                   .child(ui::text(key + "_Label")
                              .setText(label)
                              .setStyleKey(editorStyle(StyleKey::TextCaption))
                              .setWrap(true)
                              .setMaxWrapWidth(editor_density::kGridThumbSize)
                              .setHAlign(EWidgetAlignH::Center)
                              .setVAlign(EWidgetAlignV::Top)));
}

inline void updateContentTile(UIElement& child,
                             const std::string& label,
                             const std::string& itemId,
                             bool selected,
                             std::function<void(const std::string&)> onSelect,
                             std::function<void(const std::string&)> onOpen,
                             const std::string& iconPath,
                             float thumbnailSize)
{
    auto* row = dynamic_cast<UISelectableRow*>(&child);
    if (!row) {
        YA_CORE_ERROR("EditorListRows: keyed content tile '{}' is not a UISelectableRow", child._name);
        return;
    }
    if (row->_itemId != itemId) {
        row->clearTransientInputState();
    }
    row->_itemId = itemId;
    row->setSelected(selected);
    row->_onSelect = std::move(onSelect);
    row->_onDoubleClick = std::move(onOpen);
    row->_onActivate    = nullptr;
    if (UIText* text = contentRowLabel(*row)) {
        text->setText(label);
        text->_bWrap = true;
        text->_maxWrapWidth = thumbnailSize;
    }
    if (UIImage* icon = contentRowIcon(*row)) {
        icon->setAssetPath(iconPath);
        icon->setScaleMode(EImageScaleMode::Contain);
        if (!row->getChildren().empty()) {
            UIElement* content = row->getChildren().front().get();
            if (UISlot* slot = content->getSlotForChild(*icon)) {
                if (auto* box = slot->as<UIBoxSlot>()) {
                    box->setPreferredSize({thumbnailSize, thumbnailSize});
                }
            }
        }
    }
}

inline UIKeyedChildReconciler::Factory makeContentRowFactory()
{
    return [](const std::string& key, size_t) {
        return contentRow(key, key, key, {}, {}).release();
    };
}

inline void bindEditorListRowSlot(UISlot& slot, const std::string&, size_t)
{
    if (auto* box = slot.as<UIBoxSlot>()) {
        box->setPreferredSize({0.0f, kEditorListRowHeight});
    }
}

inline UIKeyedChildReconciler::Factory makeContentGridRowFactory()
{
    return [](const std::string& key, size_t) {
        return ui::row(key).setSpacing(8.0f).release();
    };
}

/// A button whose child label is a localization key. The label is bound
/// reactively (see LocalizedText), so a language switch re-labels it in place
/// with no rebuild. `label` is the English source string AND the lookup key —
/// the short-label policy: when a language table has no entry the source shows
/// through unchanged. Labels that need disambiguation use the 3-arg overload.
inline ui::UIButtonWidgetBuilder labeledButton(std::string key, const std::string& label)
{
    std::string labelKey = key + "_Label";
    return ui::button(std::move(key))
        .setContentPadding({6.0f, 2.0f})
        .child(ui::text(std::move(labelKey))
                   .localize(label)
                   .setStyleKey(editorStyle(StyleKey::Text))
                   .setHAlign(EWidgetAlignH::Center)
                   .setVAlign(EWidgetAlignV::Center));
}

/// As above, but the lookup key is a dotted identifier (`locKey`) with `source`
/// as the readable fallback — for labels whose English is ambiguous (e.g.
/// "Back") and must not collide with another same-text key.
inline ui::UIButtonWidgetBuilder labeledButton(std::string key,
                                               const std::string& locKey,
                                               const std::string& source)
{
    std::string labelKey = key + "_Label";
    return ui::button(std::move(key))
        .setContentPadding({6.0f, 2.0f})
        .child(ui::text(std::move(labelKey))
                   .localize(locKey, source)
                   .setStyleKey(editorStyle(StyleKey::Text))
                   .setHAlign(EWidgetAlignH::Center)
                   .setVAlign(EWidgetAlignV::Center));
}

/// As labeledButton, with a leading icon. `label` is the English source AND the
/// lookup key (short-label policy); the label binds reactively.
inline ui::UIButtonWidgetBuilder iconLabeledButton(std::string key,
                                                   const std::string& label,
                                                   const char* assetPath)
{
    const std::string contentKey = key + "_Content";
    const std::string iconKey    = key + "_Icon";
    const std::string labelKey   = key + "_Label";
    return ui::button(std::move(key))
        .setContentPadding({6.0f, 2.0f})
        .child(ui::row(contentKey)
                   .setSpacing(4.0f)
                   .child(ui::image(iconKey).setAssetPath(assetPath),
                          ui::boxSlot().preferredSize({editor_density::kToolbarIconSize,
                                                       editor_density::kToolbarIconSize}))
                   .child(ui::text(labelKey)
                              .localize(label)
                              .setStyleKey(editorStyle(StyleKey::Text))
                              .setHAlign(EWidgetAlignH::Left)
                              .setVAlign(EWidgetAlignV::Center)));
}

} // namespace ya
