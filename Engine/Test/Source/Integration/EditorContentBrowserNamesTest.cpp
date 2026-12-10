// One entry -> one widget name. The Content Browser used to name a grid tile
// only when a slot was created, so after a directory change the tile showed the
// new entry under the previous directory's name and every name-based lookup
// resolved to the wrong object.

#include "GameEditor/UI/Tabs/EditorContentBrowserTab.h"

#include "GUI/Declarative/Build.h"
#include "GUI/Layout/UILayout.h"
#include "GUI/Widgets/Controls/Container.h"
#include "GUI/Widgets/KeyedChildReconciler.h"
#include "GUI/Widgets/UIElement.h"
#include "GUI/Widgets/WidgetTree.h"
#include "GameEditor/UI/Shell/EditorListRows.h"

#include <gtest/gtest.h>

namespace ya
{
namespace
{

[[nodiscard]] UIElement* findByName(UIElement& root, std::string_view name)
{
    if (root._name == name) {
        return &root;
    }
    for (const auto& child : root.getChildren()) {
        if (child) {
            if (UIElement* hit = findByName(*child, name)) {
                return hit;
            }
        }
    }
    return nullptr;
}

[[nodiscard]] FileExplorer::FEntry directoryEntry(std::string name)
{
    return FileExplorer::FEntry{
        .path = std::filesystem::path("/tmp/Content") / name, .name = std::move(name), .bIsDirectory = true};
}

[[nodiscard]] FileExplorer::FEntry fileEntry(std::string name)
{
    return FileExplorer::FEntry{
        .path = std::filesystem::path("/tmp/Content") / name, .name = std::move(name), .bIsDirectory = false};
}

[[nodiscard]] FEditorContentGridRowBindings unboundTileBindings()
{
    return FEditorContentGridRowBindings{
        .iconPath   = [](const FileExplorer::FEntry&) { return std::string(editor_icons::kFile); },
        .isSelected = [](const std::filesystem::path&) { return false; },
        .select     = [](const std::filesystem::path&, bool) {},
        .activate   = [](const std::filesystem::path&, bool) {},
    };
}

struct FContentBrowserTree
{
    WidgetTree                   tree{{.width = 900, .height = 600}};
    std::shared_ptr<UIContainer> root = ui::column("Root").share();

    FContentBrowserTree()
    {
        FCanvasSlotArgs fill;
        fill.anchorMin = {0.0f, 0.0f};
        fill.anchorMax = {1.0f, 1.0f};
        (void)tree.attachToLayer(WidgetTree::ELayer::Content, root, fill);
    }
};

} // namespace

TEST(EditorContentBrowserNamesTest, GridTilesFollowTheEntryWhenTheDirectoryChanges)
{
    FContentBrowserTree fixture;
    auto row = makeContentGridRowFactory()("ContentGridRow_0", 0);
    ASSERT_TRUE(fixture.root->addChild(row).valid());
    const FEditorContentGridRowBindings bindings = unboundTileBindings();

    std::vector<FileExplorer::FEntry> listing{directoryEntry("Scenes"), directoryEntry("Scripts")};
    std::vector<std::string>          stems = editorContentEntryStems(listing);
    syncEditorContentGridRow(fixture.tree, *row, listing, stems, 0, listing.size(), 96.0f, 120.0f, 64.0f, bindings);
    ASSERT_NE(findByName(*fixture.root, "ContentTile_Scenes"), nullptr);
    ASSERT_NE(findByName(*fixture.root, "ContentTile_Scripts"), nullptr);

    std::vector<FileExplorer::FEntry> next{directoryEntry("TestTextures"), fileEntry("face.png")};
    stems = editorContentEntryStems(next);
    syncEditorContentGridRow(fixture.tree, *row, next, stems, 0, next.size(), 96.0f, 120.0f, 64.0f, bindings);

    UIElement* textureTile = findByName(*fixture.root, "ContentTile_TestTextures");
    ASSERT_NE(textureTile, nullptr);
    UIElement* textureLabel = findByName(*fixture.root, "ContentTile_TestTextures_Label");
    ASSERT_NE(textureLabel, nullptr);
    auto* labelText = dynamic_cast<UIText*>(textureLabel);
    ASSERT_NE(labelText, nullptr);
    EXPECT_EQ(labelText->getText(), "TestTextures");
    EXPECT_NE(findByName(*fixture.root, "ContentTile_face.png"), nullptr);

    EXPECT_EQ(findByName(*fixture.root, "ContentTile_Scenes"), nullptr);
    EXPECT_EQ(findByName(*fixture.root, "ContentTile_Scenes_Label"), nullptr);
    EXPECT_EQ(findByName(*fixture.root, "ContentTile_Scripts"), nullptr);

    stems = editorContentEntryStems(listing);
    syncEditorContentGridRow(fixture.tree, *row, listing, stems, 0, listing.size(), 96.0f, 120.0f, 64.0f, bindings);
    EXPECT_NE(findByName(*fixture.root, "ContentTile_Scenes"), nullptr);
    EXPECT_EQ(findByName(*fixture.root, "ContentTile_TestTextures"), nullptr);
    EXPECT_EQ(findByName(*fixture.root, "ContentTile_face.png"), nullptr);
}

TEST(EditorContentBrowserNamesTest, GridTilesKeepTheirWidgetWhileTheEntryStays)
{
    FContentBrowserTree fixture;
    auto row = makeContentGridRowFactory()("ContentGridRow_0", 0);
    ASSERT_TRUE(fixture.root->addChild(row).valid());
    const FEditorContentGridRowBindings bindings = unboundTileBindings();

    const std::vector<FileExplorer::FEntry> listing{directoryEntry("Scenes"), fileEntry("hero.png")};
    const std::vector<std::string>          stems = editorContentEntryStems(listing);
    syncEditorContentGridRow(fixture.tree, *row, listing, stems, 0, listing.size(), 96.0f, 120.0f, 64.0f, bindings);
    UIElement* first = findByName(*fixture.root, "ContentTile_Scenes");
    ASSERT_NE(first, nullptr);

    syncEditorContentGridRow(fixture.tree, *row, listing, stems, 0, listing.size(), 96.0f, 120.0f, 64.0f, bindings);
    EXPECT_EQ(findByName(*fixture.root, "ContentTile_Scenes"), first);
}

TEST(EditorContentBrowserNamesTest, ListRowsFollowTheEntryWhenTheDirectoryChanges)
{
    FContentBrowserTree fixture;
    auto entries = ui::column("Entries").share();
    ASSERT_TRUE(fixture.root->addChild(entries).valid());
    UIKeyedChildReconciler reconciler(fixture.tree, *entries, makeContentRowFactory());

    const auto reconcileListing = [&reconciler](const std::vector<FileExplorer::FEntry>& listing) {
        const std::vector<std::string> stems = editorContentEntryStems(listing);
        std::vector<std::string>       keys;
        keys.reserve(stems.size());
        for (const std::string& stem : stems) {
            keys.push_back(editorContentEntryKey(kEditorContentEntryPrefix, stem));
        }
        (void)reconciler.reconcile(
            keys,
            [&listing](UIElement& child, const std::string&, size_t index) {
                const FileExplorer::FEntry& entry = listing[index];
                updateContentRow(child, entry.name, entry.name, false, {}, {}, entry.bIsDirectory);
            },
            bindEditorListRowSlot);
    };

    reconcileListing({directoryEntry("Scenes"), directoryEntry("Scripts")});
    ASSERT_NE(findByName(*fixture.root, "ContentEntry_Scenes"), nullptr);

    reconcileListing({directoryEntry("TestTextures"), fileEntry("face.png")});
    EXPECT_NE(findByName(*fixture.root, "ContentEntry_TestTextures"), nullptr);
    EXPECT_EQ(findByName(*fixture.root, "ContentEntry_Scenes"), nullptr);
    EXPECT_EQ(findByName(*fixture.root, "ContentEntry_Scripts"), nullptr);

    reconcileListing({directoryEntry("Scenes"), directoryEntry("Scripts")});
    EXPECT_NE(findByName(*fixture.root, "ContentEntry_Scenes"), nullptr);
    EXPECT_EQ(findByName(*fixture.root, "ContentEntry_TestTextures"), nullptr);
}

TEST(EditorContentBrowserNamesTest, EntryStemsKeepOneNamePerEntryInListingOrder)
{
    const std::vector<FileExplorer::FEntry> listing{fileEntry("a.png"), fileEntry("a.png"), fileEntry("b.png")};
    const std::vector<std::string>          stems = editorContentEntryStems(listing);
    ASSERT_EQ(stems.size(), 3u);
    EXPECT_EQ(stems[0], "a.png");
    EXPECT_EQ(stems[1], "a.png#2");
    EXPECT_EQ(stems[2], "b.png");

    EXPECT_EQ(editorContentEntryKey(kEditorContentTilePrefix, stems[0]), "ContentTile_a.png");
    EXPECT_EQ(editorContentEntryKey(kEditorContentTilePrefix, stems[1]), "ContentTile_a.png#2");
    EXPECT_EQ(editorContentEntryKey(kEditorContentEntryPrefix, stems[2]), "ContentEntry_b.png");

    EXPECT_TRUE(editorContentEntryStems({}).empty());
}

} // namespace ya
