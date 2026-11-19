#include "GameEditor/EditorLayer.h"
#include "GameEditor/UI/Shell/EditorDocumentSession.h"

#include "Core/System/VirtualFileSystem.h"

#include "GUI/Widgets/UIDocumentStore.h"
#include "Scene/Core/Scene.h"
#include "Scene/Core/SceneWidgetEntry.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <string>

namespace ya
{

namespace
{

/// Authoring resolves Content:... through the VFS, where : separates the mount
/// from the sub-path. With no Content mount, translatePath() falls back to
/// treating the colon as a physical path character and writes a literal
/// Content:... directory -- which Windows cannot check out. Root the mount in
/// the OS temp directory so the test writes nothing into the tree.
struct FScopedContentMount
{
    std::filesystem::path root;

    FScopedContentMount()
    {
        root = std::filesystem::temp_directory_path() / "ya-editor-gameui-authoring-test";
        std::filesystem::remove_all(root);
        std::filesystem::create_directories(root);
        if (VirtualFileSystem::get() == nullptr)
        {
            VirtualFileSystem::init();
        }
        VirtualFileSystem::get()->mount("Content", root);
    }

    ~FScopedContentMount()
    {
        VirtualFileSystem::get()->unmount("Content");
        std::filesystem::remove_all(root);
    }
};

} // namespace

TEST(EditorGameUIAuthoringTest, ChosenNameStepsZOrderAndEntryFields)
{
    FScopedContentMount  content;
    EditorDocumentRegistry documents;
    UIDocumentStore        uiDocuments;
    EditorLayer            layer{nullptr};
    layer.bindDocumentServices(&documents, &uiDocuments);

    Scene scene{"World"};
    layer.setEditableScene(&scene);
    SceneWidgetEntry existing;
    existing.entryId      = "Old";
    existing.documentPath = "Content:UI/Old.yaui.json";
    existing.zOrder       = 30;
    scene.addWidgetEntry(existing);

    ASSERT_TRUE(layer.createAndMountGameUIAt("Content:UI", "HUD"));
    ASSERT_EQ(scene.getWidgetEntries().size(), 2u);
    const SceneWidgetEntry* hud = nullptr;
    for (const SceneWidgetEntry& entry : scene.getWidgetEntries()) {
        if (entry.entryId == "HUD") {
            hud = &entry;
        }
    }
    ASSERT_NE(hud, nullptr);
    EXPECT_EQ(hud->documentPath, "Content:UI/HUD.yaui.json");
    EXPECT_EQ(hud->zOrder, 40);
    EXPECT_FALSE(hud->bModal);
    EXPECT_FALSE(hud->bPausesGame);
    EXPECT_EQ(hud->clock, ESceneWidgetClock::Real);

    EXPECT_FALSE(layer.createAndMountGameUIAt("Content:UI", "HUD"));
    EXPECT_FALSE(layer.createAndMountGameUIAt("Content:UI", ""));
    EXPECT_FALSE(layer.createAndMountGameUIAt("Content:UI", "A/B"));
    EXPECT_EQ(scene.getWidgetEntries().size(), 2u);

    layer.setSelectedWidgetEntryId("HUD");
    layer.setSelectedWidgetEntryModal(true);
    layer.setSelectedWidgetEntryPausesGame(true);
    layer.setSelectedWidgetEntryClock(ESceneWidgetClock::Game);
    layer.setSelectedWidgetEntryZOrder(12);
    EXPECT_TRUE(hud->bModal);
    EXPECT_TRUE(hud->bPausesGame);
    EXPECT_EQ(hud->clock, ESceneWidgetClock::Game);
    EXPECT_EQ(hud->zOrder, 12);

    Scene empty{"Empty"};
    layer.setEditableScene(&empty);
    ASSERT_TRUE(layer.createAndMountGameUIAt("Content:Screens", "Panel"));
    ASSERT_EQ(empty.getWidgetEntries().size(), 1u);
    EXPECT_EQ(empty.getWidgetEntries().front().documentPath, "Content:Screens/Panel.yaui.json");
    EXPECT_EQ(empty.getWidgetEntries().front().zOrder, 10);
}

TEST(EditorGameUIAuthoringTest, UiScriptTemplateShowsClickAndCancel)
{
    const std::string source = EditorLayer::uiScriptTemplate();
    EXPECT_NE(source.find("function S:onInit()"), std::string::npos);
    EXPECT_NE(source.find("function S:onUpdate(dt)"), std::string::npos);
    EXPECT_NE(source.find("function S:onCancel()"), std::string::npos);
    EXPECT_NE(source.find("self:find(\"Button\")"), std::string::npos);
    EXPECT_NE(source.find("onClicked:add(self, function()"), std::string::npos);
    EXPECT_NE(source.find("return S"), std::string::npos);
}

} // namespace ya
