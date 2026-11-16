#include "GameEditor/Inspector/EditorComponentSectionRegistry.h"
#include "GameEditor/UI/Sections/EditorMeshRendererSection.h"

#include "Core/Common/AssetTypeRegistry.h"
#include "Core/Reflection/Reflection.h"
#include "ECS/Component.h"
#include "ECS/Component/Mesh/MeshRendererComponent.h"
#include "GUI/Widgets/Controls/Button.h"
#include "GUI/Widgets/Controls/ComboBox.h"
#include "GUI/Widgets/WidgetTree.h"
#include "GameEditor/EditorLayer.h"
#include "GameRuntime/App.h"
#include "Resource/Core/Material/MaterialDocument.h"
#include "Resource/Core/Material/MaterialFamilies.h"
#include "Resource/Core/Mesh/BuiltinMeshAssets.h"
#include "Scene/Core/Scene.h"

#include "AssetRefTestResolver.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <memory>
#include <string>

namespace ya
{
namespace
{

template <typename T>
[[nodiscard]] T* findControl(UIElement& root, std::string_view key)
{
    for (const auto& child : root.getChildren()) {
        if (!child) {
            continue;
        }
        const std::string& identity = child->_stableKey.empty() ? child->_name : child->_stableKey;
        if (identity == key) {
            if (auto* typed = dynamic_cast<T*>(child.get())) {
                return typed;
            }
        }
        if (auto* found = findControl<T>(*child, key)) {
            return found;
        }
    }
    return nullptr;
}

struct FFixture
{
    App         app;
    EditorLayer layer{&app};
    Scene       scene{"MeshRendererSection"};
    Scene*      previousScene = nullptr;
    Entity*     entity        = nullptr;
    MeshRendererComponent* renderer = nullptr;
    test::FPathIdTestResolver resolver;
    test::FPathIdTestScope    resolverScope{&resolver};

    FFixture()
    {
        reflection::ensureRegistryReady();
        registerBuiltinMaterialFamilies();
        previousScene = layer.getHierarchyScene();
        layer.setEditableScene(&scene);
        layer.setCurrentScenePath("ProjectContent://Scenes/MeshRendererSection.scene.json");

        Node* node = scene.createNode3D("Hero", scene.getRootNode());
        entity     = node->getEntity();
        renderer   = entity->addComponent<MeshRendererComponent>();
    }

    ~FFixture() { layer.setEditableScene(previousScene); }

    [[nodiscard]] uint64_t entityUuid() const { return entity->getComponent<IDComponent>()->_id.value; }

    std::shared_ptr<EditorMeshRendererSection> attach(WidgetTree& tree)
    {
        auto section = std::make_shared<EditorMeshRendererSection>(
            "Mesh", layer, entityUuid(), []() {}, EditorAssetPickerCallback{}, EditorRevealAssetCallback{},
            EditorStringPrompt{});
        EXPECT_TRUE(tree.attach(*tree.getLayer(WidgetTree::ELayer::Content), section).valid());
        section->sync(tree);
        tree.tick(1.0f / 60.0f);
        return section;
    }
};

TEST(EditorMeshRendererSectionTest, MeshComboWritesBuiltinIdentity)
{
    FFixture fixture;
    WidgetTree tree({.width = 420, .height = 320});
    auto section = fixture.attach(tree);

    auto* combo = findControl<UIComboBox>(*section, "MeshMesh");
    ASSERT_NE(combo, nullptr);
    ASSERT_EQ(combo->_items.size(), kBuiltinMeshAssets.size() + 1);

    const std::size_t cubeIndex = [] {
        for (std::size_t i = 0; i < kBuiltinMeshAssets.size(); ++i) {
            if (kBuiltinMeshAssets[i].geometry == EPrimitiveGeometry::Cube) {
                return i;
            }
        }
        return std::size_t{0};
    }();
    combo->select(static_cast<int>(cubeIndex) + 1);

    EXPECT_EQ(fixture.renderer->mesh.getAssetId(), builtinMeshIds()[cubeIndex]);
    EXPECT_EQ(fixture.renderer->mesh.getHint(), "Builtin://Mesh/Cube");
    tree.detach(*section);
}

TEST(EditorMeshRendererSectionTest, InPlaceSlotOffersFamilyParamsAndWritesBack)
{
    FFixture fixture;
    WidgetTree tree({.width = 420, .height = 520});
    auto section = fixture.attach(tree);
    ASSERT_TRUE(fixture.renderer->materials.empty());
    tree.detach(*section);

    // Add a slot through the same button the inspector uses.
    auto section2 = std::make_shared<EditorMeshRendererSection>(
        "Mesh", fixture.layer, fixture.entityUuid(), []() {}, EditorAssetPickerCallback{},
        EditorRevealAssetCallback{}, EditorStringPrompt{});
    WidgetTree tree2({.width = 420, .height = 520});
    ASSERT_TRUE(tree2.attach(*tree2.getLayer(WidgetTree::ELayer::Content), section2).valid());
    section2->sync(tree2);

    auto* add = findControl<UIButton>(*section2, "MeshRendererAddSlot");
    ASSERT_NE(add, nullptr);
    add->onClicked.broadcast();
    section2->sync(tree2);
    tree2.tick(1.0f / 60.0f);
    ASSERT_EQ(fixture.renderer->materials.size(), 1u);

    auto* family = findControl<UIComboBox>(*section2, "MeshSlot0ParamsFamily");
    ASSERT_NE(family, nullptr);
    const auto phong = std::find(family->_items.begin(), family->_items.end(), "phong");
    ASSERT_NE(phong, family->_items.end());
    family->select(static_cast<int>(std::distance(family->_items.begin(), phong)));

    EXPECT_EQ(fixture.renderer->materials[0].inPlace.family, "phong");
    ASSERT_NE(fixture.renderer->materials[0].inPlace.paramsAs<FPhongFamilyParams>(), nullptr);

    auto* params = findControl<UIElement>(*section2, "MeshSlot0ParamsParams");
    EXPECT_NE(params, nullptr);
    tree2.detach(*section2);
}

TEST(EditorMeshRendererSectionTest, MakeUniqueCopiesEffectiveParamsAndClearsAsset)
{
    FFixture fixture;
    const std::string path = "Mem://Lit.ya.material.json";
    const AssetId     id   = *fixture.resolver.uuidForPath(path);
    auto document          = std::make_shared<FMaterialDocument>();
    document->header       = {.type = "material", .version = 1, .uuid = id};
    std::string error;
    ASSERT_TRUE(document->material.setFamily("phong", error)) << error;
    document->material.paramsAs<FPhongFamilyParams>()->diffuse = glm::vec3(0.25f, 0.5f, 0.75f);
    ASSERT_NE(AssetTypeRegistry::get().store<FMaterialDocument>(), nullptr);
    AssetTypeRegistry::get().store<FMaterialDocument>()->registerAsset(path, document);

    FMaterialSlot slot;
    slot.asset.setPath(path);
    ASSERT_TRUE(slot.asset.hasAsset());
    fixture.renderer->materials.push_back(slot);

    WidgetTree tree({.width = 420, .height = 520});
    auto section = fixture.attach(tree);
    auto* unique = findControl<UIButton>(*section, "MeshSlot0MakeUnique");
    ASSERT_NE(unique, nullptr);
    unique->onClicked.broadcast();

    EXPECT_FALSE(fixture.renderer->materials[0].asset.hasAsset());
    ASSERT_TRUE(fixture.renderer->materials[0].inPlace.hasFamily());
    ASSERT_NE(fixture.renderer->materials[0].inPlace.paramsAs<FPhongFamilyParams>(), nullptr);
    EXPECT_EQ(fixture.renderer->materials[0].inPlace.paramsAs<FPhongFamilyParams>()->diffuse,
              glm::vec3(0.25f, 0.5f, 0.75f));
    AssetTypeRegistry::get().store<FMaterialDocument>()->unload(path);
    tree.detach(*section);
}

} // namespace
} // namespace ya
