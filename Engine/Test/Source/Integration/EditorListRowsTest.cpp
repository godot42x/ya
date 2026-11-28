#include "GameEditor/UI/Shell/EditorListRows.h"
#include "Audio/AudioAssetRef.h"
#include "Core/Common/AssetRef.h"
#include "Core/Common/AssetTypeRegistry.h"
#include "GUI/Widgets/Controls/Image.h"
#include "GUI/Widgets/Controls/Text.h"

#include <gtest/gtest.h>

#include <optional>
#include <string>
#include <vector>

namespace ya
{

TEST(EditorListRowsTest, ContentRowUpdaterRefreshesSelectionWithoutRebuildingInstance)
{
    auto row = contentRow("Entry", "Alpha/", "Alpha", {}, {}).share();
    ASSERT_FALSE(row->_bSelected);

    bool selected = false;
    updateContentRow(*row, "Alpha/", "Alpha", true, [&](const std::string& id) {
        EXPECT_EQ(id, "Alpha");
        selected = true;
    }, {}, true);
    EXPECT_TRUE(row->_bSelected);

    selected = false;
    if (row->_onSelect) {
        row->_onSelect("Alpha");
    }
    EXPECT_TRUE(selected);

    UIText* label = contentRowLabel(*row);
    ASSERT_NE(label, nullptr);
    EXPECT_EQ(label->getText(), "Alpha/");

    UIImage* icon = contentRowIcon(*row);
    ASSERT_NE(icon, nullptr);
    EXPECT_EQ(icon->_assetPath, editor_icons::kFolder);

    updateContentRow(*row, "file.txt", "file.txt", false, {}, {}, false);
    EXPECT_EQ(contentRowLabel(*row)->getText(), "file.txt");
    EXPECT_EQ(contentRowIcon(*row)->_assetPath, editor_icons::kFile);
}

TEST(EditorListRowsTest, ContentTileUpdaterSetsPreviewPathAndSelection)
{
    auto tile = contentTile("Tile", "ao.jpg", "ao.jpg", {}, {}).share();
    ASSERT_FALSE(tile->_bSelected);

    updateContentTile(*tile,
                      "ao.jpg",
                      "ao.jpg",
                      true,
                      {},
                      {},
                      editor_icons::kFile,
                      64.0f);
    EXPECT_TRUE(tile->_bSelected);
    ASSERT_NE(contentRowLabel(*tile), nullptr);
    EXPECT_EQ(contentRowLabel(*tile)->getText(), "ao.jpg");
    ASSERT_NE(contentRowIcon(*tile), nullptr);
    EXPECT_EQ(contentRowIcon(*tile)->_assetPath, editor_icons::kFile);
    EXPECT_EQ(contentRowIcon(*tile)->getScaleMode(), EImageScaleMode::Contain);
    EXPECT_TRUE(contentRowLabel(*tile)->_bWrap);
    EXPECT_FLOAT_EQ(contentRowLabel(*tile)->_maxWrapWidth, 64.0f);

    UIImage* icon = contentRowIcon(*tile);
    ASSERT_NE(icon, nullptr);
    icon->clearPaintDirty();
    updateContentTile(*tile, "ao.jpg", "ao.jpg", true, {}, {}, editor_icons::kFile, 64.0f);
    EXPECT_FALSE(icon->isPaintDirty());
    EXPECT_EQ(icon->_assetPath, editor_icons::kFile);

    updateContentTile(*tile, "ao.jpg", "ao.jpg", true, {}, {}, "Engine://Content/face.png", 64.0f);
    EXPECT_TRUE(icon->isPaintDirty());
    EXPECT_EQ(icon->_assetPath, "Engine://Content/face.png");
}

TEST(EditorListRowsTest, IconLabeledButtonHostsImageAndLabel)
{
    auto button = iconLabeledButton("Play", "Play", editor_icons::kPlay).share();
    ASSERT_FALSE(button->getChildren().empty());
    UIElement* content = button->getChildren().front().get();
    ASSERT_NE(content, nullptr);
    UIImage* icon = nullptr;
    UIText*  label = nullptr;
    for (const auto& child : content->getChildren()) {
        if (auto* image = dynamic_cast<UIImage*>(child.get())) {
            icon = image;
        }
        else if (auto* text = dynamic_cast<UIText*>(child.get())) {
            label = text;
        }
    }
    ASSERT_NE(icon, nullptr);
    ASSERT_NE(label, nullptr);
    EXPECT_EQ(icon->_assetPath, editor_icons::kPlay);
    // The label is a localization binding (source string = its own key), so it
    // resolves through the manager: English passthrough shows the source.
    EXPECT_EQ(label->resolvedText(), "Play");
}

TEST(EditorListRowsTest, TextureAssetsComeFromTheRegisteredTypeNotACopiedList)
{
    // TextureRef::assetTypeDesc() lists .dds/.ktx/.ktx2 as texture extensions; the
    // editor used to stop at .hdr, so those files read as unknown and the browser
    // showed the generic icon for a real texture.
    EXPECT_TRUE(isEditorTexturePath("Content:Textures/albedo.dds"));
    EXPECT_TRUE(isEditorTexturePath("Content:Textures/albedo.ktx"));
    EXPECT_TRUE(isEditorTexturePath("Content:Textures/albedo.ktx2"));
    EXPECT_TRUE(isEditorTexturePath("Content/Textures/hero.png"));
    EXPECT_FALSE(isEditorTexturePath("Content:Audio/click.ogg"));
    EXPECT_FALSE(isEditorTexturePath("Content/Scripts/Battle.lua"));
    EXPECT_FALSE(isEditorTexturePath(""));
}

TEST(EditorListRowsTest, AssetClassificationAgreesWithEveryRegisteredExtension)
{
    // The guard against a second extension list: for every extension the registry
    // knows, the editor's verdict must equal the type registry's. The old suffix test
    // (png..hdr) disagrees on .dds/.ktx/.ktx2 and fails here, so a copied list cannot
    // pass by being "close enough" to the type it is meant to describe.
    const std::vector<AssetTypeDesc> types = AssetTypeRegistry::get().types();
    ASSERT_FALSE(types.empty());
    int checked = 0;
    for (const AssetTypeDesc& type : types) {
        for (const std::string& extension : type.extensions) {
            const std::string                  path    = "Content/Sample" + extension;
            const std::optional<AssetTypeDesc> claimed = AssetTypeRegistry::get().findByPath(path);
            ASSERT_TRUE(claimed.has_value()) << path;
            const bool bTexture = claimed->refType == type_index_v<TextureRef>;
            const bool bAudio   = claimed->refType == type_index_v<AudioAssetRef>;
            EXPECT_EQ(isEditorTexturePath(path), bTexture) << path;
            EXPECT_EQ(isEditorAudioPath(path), bAudio) << path;
            EXPECT_EQ(isEditorInspectableAssetPath(path), bTexture || bAudio) << path;
            ++checked;
        }
    }
    EXPECT_GT(checked, 0);
}

TEST(EditorListRowsTest, AudioAssetTypeIsDeclaredByTheAudioModule)
{
    const std::optional<AssetTypeDesc> audio = AssetTypeRegistry::get().findByRefType(type_index_v<AudioAssetRef>);
    ASSERT_TRUE(audio.has_value());
    EXPECT_EQ(audio->name, "Audio");
    // Only what the backend decodes: a format without a decoder must not read as
    // auditionable audio just because the list looks tidier with it.
    EXPECT_EQ(audio->extensions, (std::vector<std::string>{".ogg"}));
}

TEST(EditorListRowsTest, AudioAssetsAreRecognisedApartFromTexturesAndUnknownFiles)
{
    // The Asset Inspector auditions .ogg; a texture previews; anything else is
    // unknown and keeps the generic status.
    EXPECT_TRUE(isEditorAudioPath("Content:Audio/click.ogg"));
    EXPECT_FALSE(isEditorAudioPath("Content:Audio/click.OGG"));
    EXPECT_FALSE(isEditorAudioPath("Content/Textures/hero.png"));
    EXPECT_FALSE(isEditorAudioPath("Content/Scripts/Battle.lua"));
    EXPECT_FALSE(isEditorAudioPath(""));
    // The shared inspectable predicate is exactly the union the browser selects on.
    EXPECT_TRUE(isEditorInspectableAssetPath("Content:Audio/click.ogg"));
    EXPECT_TRUE(isEditorInspectableAssetPath("Content/Textures/hero.png"));
    EXPECT_FALSE(isEditorInspectableAssetPath("Content/Scripts/Battle.lua"));
    EXPECT_FALSE(isEditorInspectableAssetPath("a.mp3"));
}

TEST(EditorListRowsTest, RegisteredDocumentsKeepTheNoViewPath)
{
    // The inspector has two views (texture, audio); neither answers for a document type.
    // Document assets are opened by the browser's own openers, and before this change they
    // reached refresh() through the "not audio" branch -- the enum must keep them out and
    // return NoView, not grow a third view for every registered type.
    for (const char* path : {"Content/Materials/floor.ya.material.json",
                             "Content/SpriteAnimations/hero.yaanim.json",
                             "Content/Prefabs/chair.prefab.json"}) {
        const std::optional<AssetTypeDesc> type = AssetTypeRegistry::get().findByPath(path);
        ASSERT_TRUE(type.has_value()) << path;
        EXPECT_NE(type->refType, type_index_v<TextureRef>) << path;
        EXPECT_NE(type->refType, type_index_v<AudioAssetRef>) << path;
        EXPECT_FALSE(isEditorTexturePath(path)) << path;
        EXPECT_FALSE(isEditorAudioPath(path)) << path;
        EXPECT_FALSE(isEditorInspectableAssetPath(path)) << path;
    }
}

} // namespace ya
