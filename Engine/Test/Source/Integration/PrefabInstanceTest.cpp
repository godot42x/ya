#include "Core/Common/AssetDependencyProducer.h"
#include "Core/Common/AssetTypeRegistry.h"
#include "Core/Reflection/DeferredInitializer.h"
#include "ECS/Entity.h"
#include "Hierarchy/Node.h"
#include "ECS/Component/Mesh/MeshRendererComponent.h"
#include "ECS/Systems/AnimatorComponent.h"
#include "Scene/Core/Scene.h"
#include "Scene/Serialization/PrefabDocument.h"
#include "Scene/Serialization/PrefabInstance.h"
#include "Scene/Serialization/SceneSerializer.h"
#include "ECS/Systems/Components/CameraComponent.h"
#include "ECS/Systems/TransformSystem.h"
#include "Scene3D/TransformComponent.h"
#include "AssetRefTestResolver.h"
#include "GameEditor/UI/Ops/EditorPrefabOps.h"

#include <algorithm>
#include <gtest/gtest.h>

namespace ya
{

namespace
{

void ensureReflectionReady()
{
    static bool bInitialized = false;
    if (!bInitialized) {
        reflection::DeferredInitializerQueue::instance().executeAll();
        bInitialized = true;
    }
}

nlohmann::json makeMaterialSlot(const char* uuid)
{
    return nlohmann::json::object({{"asset", nlohmann::json::object({{"uuid", uuid}})}});
}

FPrefabDocument makePrefab()
{
    FPrefabDocument document;
    document.header.type = "prefab";
    document.header.version = 1;
    document.header.uuid = AssetId::generate();
    document.root = "Root";

    FPrefabNode root;
    root.id = "Root";
    root.name = "Hero";
    root.components["TransformComponent"] = {{"_position", {0.0f, 0.0f, 0.0f}},
                                             {"_rotation", {0.0f, 0.0f, 0.0f}},
                                             {"_scale", {1.0f, 1.0f, 1.0f}}};

    FPrefabNode body;
    body.id = "Root/Body";
    body.name = "Body";
    body.parent = "Root";
    body.components["TransformComponent"] = {{"_position", {0.0f, 1.0f, 0.0f}},
                                             {"_rotation", {0.0f, 0.0f, 0.0f}},
                                             {"_scale", {1.0f, 1.0f, 1.0f}}};
    body.components["MeshRendererComponent"] = nlohmann::json::object();
    body.components["MeshRendererComponent"]["mesh"] = {
        {"uuid", "551b4010-1b12-415f-9ed1-7aef3a15b1d1"},
        {"hint", "Builtin://Mesh/Cube"},
    };
    body.components["MeshRendererComponent"]["materials"] = nlohmann::json::array();
    body.components["MeshRendererComponent"]["materials"].push_back(
        makeMaterialSlot("5f1c2a7e-9d4b-4c62-8a31-0e7b4d9f2c10"));



    FPrefabNode sword;
    sword.id = "Root/Sword";
    sword.name = "Sword";
    sword.parent = "Root";
    sword.components["TransformComponent"] = {{"_position", {0.0f, 0.0f, 0.0f}},
                                              {"_rotation", {0.0f, 0.0f, 0.0f}},
                                              {"_scale", {1.0f, 1.0f, 1.0f}}};

    document.nodes = {root, body, sword};
    return document;
}

struct InstanceFixture : public testing::Test
{
    test::FPathIdTestResolver resolver;
    test::FPathIdTestScope    resolverScope{&resolver};
    Scene                     scene{"PrefabScene"};

    std::pair<Node*, PrefabInstanceComponent*> makeInstance(const FPrefabDocument& document)
    {
        Node* node = scene.createNode3D("Hero", scene.getRootNode());
        auto* entity = node->getEntity();
        auto* instance = entity->addComponent<PrefabInstanceComponent>();
        instance->prefab.setAssetId(document.header.uuid, "Content/hero.prefab.json");
        return {node, instance};
    }
};

TEST(PrefabInstanceTest, ParsesDocumentAndRejectsNestedInstances)
{
    ensureReflectionReady();
    const std::optional<AssetTypeDesc> prefabType =
        AssetTypeRegistry::get().findByPath("Content/hero.prefab.json");
    ASSERT_TRUE(prefabType.has_value());
    EXPECT_EQ(prefabType->name, "prefab");
    ASSERT_FALSE(prefabType->extensions.empty());
    EXPECT_EQ(prefabType->extensions.front(), ".prefab.json");

    const FPrefabDocument document = makePrefab();
    const nlohmann::json json = serializePrefabDocumentJson(document);

    FPrefabDocument parsed;
    std::string error;
    ASSERT_TRUE(parsePrefabDocumentJson(json, parsed, error)) << error;
    ASSERT_EQ(parsed.root, "Root");
    ASSERT_EQ(parsed.nodes.size(), 3u);
    ASSERT_NE(parsed.findNode("Root/Body"), nullptr);

    nlohmann::json nested = json;
    nested["nodes"][1]["prefab"] = {{"uuid", document.header.uuid.toString()}};
    EXPECT_FALSE(parsePrefabDocumentJson(nested, parsed, error));

    nlohmann::json nestedComponent = json;
    nestedComponent["nodes"][1]["components"]["PrefabInstanceComponent"] = nlohmann::json::object();
    EXPECT_FALSE(parsePrefabDocumentJson(nestedComponent, parsed, error));

    // Parsing the typed document through the registered asset traits is the
    // same code path the asset store uses.
    std::shared_ptr<FPrefabDocument> typed = PrefabDocumentTraits::parse(json.dump(), error);
    ASSERT_NE(typed, nullptr) << error;
    EXPECT_EQ(typed->header.uuid, document.header.uuid);
}

TEST_F(InstanceFixture, ExpandsAppliesOverridesAddedRemovedAndChildren)
{
    ensureReflectionReady();
    FPrefabDocument document = makePrefab();
    auto [rootNode, instance] = makeInstance(document);

    instance->setOverride("Root", "TransformComponent", "_position", {1.0f, 2.0f, 3.0f});
    instance->setOverride("Root/Body", "TransformComponent", "_scale", {2.0f, 2.0f, 2.0f});
    instance->setOverride("Root/Body", "MeshRendererComponent", "materials",
                          nlohmann::json::array({makeMaterialSlot("9a4e7c2d-6b1f-4d83-a5c0-2e8f7b1d4c36")}));
    instance->addedComponents["Root/Body"]["CameraComponent"] = {{"_fov", 33.0f}};
    instance->removedNodes.push_back("Root/Sword");

    const FPrefabExpansionResult expanded = expandPrefabInstance(scene, *rootNode->getEntity(), *instance, document);
    ASSERT_NE(expanded.root, nullptr);
    EXPECT_TRUE(expanded.unresolvedOverrides.empty());

    auto* rootTransform = rootNode->getEntity()->getComponent<TransformComponent>();
    ASSERT_NE(rootTransform, nullptr);
    EXPECT_FLOAT_EQ(rootTransform->_position.x, 1.0f);

    Entity* bodyEntity = scene.getEntityByName("Body");
    ASSERT_NE(bodyEntity, nullptr);
    auto* marker = bodyEntity->tryGetComponent<PrefabNodeComponent>();
    ASSERT_NE(marker, nullptr);
    EXPECT_EQ(marker->nodeId, "Root/Body");
    EXPECT_EQ(marker->instanceRoot, rootNode->getEntity()->getComponent<IDComponent>()->_id.value);

    auto* bodyTransform = bodyEntity->getComponent<TransformComponent>();
    ASSERT_NE(bodyTransform, nullptr);
    EXPECT_FLOAT_EQ(bodyTransform->_scale.y, 2.0f);
    TransformSystem::computeWorldMatrix(bodyTransform);
    const glm::vec3 bodyWorld = bodyTransform->getWorldPosition();
    EXPECT_FLOAT_EQ(bodyWorld.x, 1.0f);
    EXPECT_FLOAT_EQ(bodyWorld.y, 3.0f);
    EXPECT_FLOAT_EQ(bodyWorld.z, 3.0f);

    auto* bodyRenderer = bodyEntity->tryGetComponent<MeshRendererComponent>();
    ASSERT_NE(bodyRenderer, nullptr);
    ASSERT_EQ(bodyRenderer->materials.size(), 1u);
    EXPECT_EQ(bodyRenderer->materials[0].asset.getAssetId().toString(), "9a4e7c2d-6b1f-4d83-a5c0-2e8f7b1d4c36");
    EXPECT_EQ(scene.getEntityByName("Sword"), nullptr);
}

TEST_F(InstanceFixture, RuntimeEditsDoNotBecomeOverrides)
{
    ensureReflectionReady();
    FPrefabDocument document = makePrefab();
    auto [rootNode, instance] = makeInstance(document);
    instance->setOverride("Root", "TransformComponent", "_position", {1.0f, 2.0f, 3.0f});
    ASSERT_TRUE(expandPrefabInstance(scene, *rootNode->getEntity(), *instance, document).root != nullptr);

    Entity* bodyEntity = scene.getEntityByName("Body");
    ASSERT_NE(bodyEntity, nullptr);
    bodyEntity->getComponent<TransformComponent>()->_position = {9.0f, 9.0f, 9.0f};
    rootNode->getEntity()->getComponent<TransformComponent>()->_position = {7.0f, 7.0f, 7.0f};

    const nlohmann::json instanceJson = serializePrefabInstanceEntity(*rootNode->getEntity(), *instance);
    ASSERT_TRUE(instanceJson["overrides"].contains("Root"));
    ASSERT_TRUE(instanceJson["overrides"]["Root"].contains("TransformComponent"));
    EXPECT_EQ(instanceJson["overrides"]["Root"]["TransformComponent"]["_position"],
              nlohmann::json({1.0f, 2.0f, 3.0f}));
    EXPECT_FALSE(instanceJson["overrides"].contains("Root/Body") &&
                 instanceJson["overrides"]["Root/Body"].contains("TransformComponent") &&
                 instanceJson["overrides"]["Root/Body"]["TransformComponent"].contains("_position"));

    AssetId loadedId;
    std::string error;
    ASSERT_TRUE(AssetId::parse(instanceJson["prefab"]["uuid"].get<std::string>(), loadedId, error));
    EXPECT_EQ(loadedId, document.header.uuid);
    EXPECT_FALSE(instanceJson["prefab"]["hint"].get<std::string>().empty());
}

TEST_F(InstanceFixture, RevertOverrideRemovesExplicitPresence)
{
    ensureReflectionReady();
    auto [rootNode, instance] = makeInstance(makePrefab());
    instance->setOverride("Root/Body", "TransformComponent", "_position", {4.0f, 0.0f, 0.0f});
    EXPECT_TRUE(instance->hasOverride("Root/Body", "TransformComponent", "_position"));
    EXPECT_TRUE(instance->revertOverride("Root/Body", "TransformComponent", "_position"));
    EXPECT_FALSE(instance->hasOverride("Root/Body", "TransformComponent", "_position"));
    EXPECT_EQ(instance->findOverride("Root/Body", "TransformComponent", "_position"), nullptr);
}

TEST_F(InstanceFixture, ReexpandPreservesTheAuthoredAnimatorClip)
{
    ensureReflectionReady();
    FPrefabDocument document = makePrefab();
    auto [rootNode, instance] = makeInstance(document);

    // The instance authors the animator: clip selection and the held playback
    // mode are scene data, not runtime sampling state. Re-instantiation may
    // drop the runtime side, but the clip the scene named must come back.
    instance->addedComponents["Root/Body"]["AnimatorComponent"] = {
        {"currentClip", "walk"},
        {"mode", "FixedFrame"},
        {"fixedTime", 12.0},
    };
    ASSERT_TRUE(expandPrefabInstance(scene, *rootNode->getEntity(), *instance, document).root != nullptr);

    Entity* body = scene.getEntityByName("Body");
    ASSERT_NE(body, nullptr);
    auto* animator = body->tryGetComponent<AnimatorComponent>();
    ASSERT_NE(animator, nullptr);
    EXPECT_EQ(animator->currentClip, "walk");
    EXPECT_EQ(animator->mode, EAnimatorPlayMode::FixedFrame);
    EXPECT_DOUBLE_EQ(animator->fixedTime, 12.0);

    // Diverge the runtime playhead, then re-expand (the prefab re-instantiation
    // path). The authored fields must survive; runtime state may not.
    animator->_time = 7.0;
    ASSERT_TRUE(expandPrefabInstance(scene, *rootNode->getEntity(), *instance, document).root != nullptr);

    body = scene.getEntityByName("Body");
    ASSERT_NE(body, nullptr);
    auto* after = body->tryGetComponent<AnimatorComponent>();
    ASSERT_NE(after, nullptr);
    EXPECT_EQ(after->currentClip, "walk");
    EXPECT_EQ(after->mode, EAnimatorPlayMode::FixedFrame);
    EXPECT_DOUBLE_EQ(after->fixedTime, 12.0);
}

TEST_F(InstanceFixture, ReexpandPreservesUnresolvedOverridesAndSupportsNodeChanges)
{
    ensureReflectionReady();
    FPrefabDocument document = makePrefab();
    auto [rootNode, instance] = makeInstance(document);
    instance->setOverride("Root/Ghost", "TransformComponent", "_position", {5.0f, 0.0f, 0.0f});
    instance->setOverride("Root/Body", "GhostComponent", "value", 1);
    EXPECT_EQ(instance->unresolvedOverrides(document).size(), 2u);

    ASSERT_TRUE(expandPrefabInstance(scene, *rootNode->getEntity(), *instance, document).root != nullptr);
    EXPECT_EQ(instance->unresolvedOverrides(document).size(), 2u);

    // Remove a prefab node in a new document revision; the stale override for
    // the removed node must stay queryable instead of being dropped.
    FPrefabDocument revised = document;
    revised.nodes.erase(std::remove_if(revised.nodes.begin(), revised.nodes.end(), [](const FPrefabNode& node) {
                            return node.id == "Root/Sword";
                        }),
                        revised.nodes.end());
    ASSERT_TRUE(expandPrefabInstance(scene, *rootNode->getEntity(), *instance, revised).root != nullptr);
    EXPECT_EQ(instance->unresolvedOverrides(revised).size(), 2u);
    EXPECT_EQ(scene.getEntityByName("Sword"), nullptr);
}

TEST_F(InstanceFixture, EditorEditRecordsExplicitOverride)
{
    ensureReflectionReady();
    FPrefabDocument document = makePrefab();
    auto [rootNode, instance] = makeInstance(document);
    ASSERT_TRUE(expandPrefabInstance(scene, *rootNode->getEntity(), *instance, document).root != nullptr);
    Entity* body = scene.getEntityByName("Body");
    ASSERT_NE(body, nullptr);
    body->getComponent<TransformComponent>()->_position = {3.0f, 4.0f, 5.0f};
    ASSERT_TRUE(recordPrefabOverride(*body, "TransformComponent", "_position"));
    const nlohmann::json* value = instance->findOverride("Root/Body", "TransformComponent", "_position");
    ASSERT_NE(value, nullptr);
    EXPECT_EQ(*value, nlohmann::json({3.0f, 4.0f, 5.0f}));
}

TEST_F(InstanceFixture, HotReloadGenerationReexpands)
{
    ensureReflectionReady();
    FPrefabDocument document = makePrefab();
    auto [rootNode, instance] = makeInstance(document);
    auto slot = std::make_shared<AssetSlot<FPrefabDocument>>();
    slot->state = EAssetSlotState::Ready;
    slot->resource = std::make_shared<FPrefabDocument>(document);
    slot->generation = 1;
    instance->prefab._handle = slot;
    ASSERT_TRUE(expandPrefabInstance(scene, *rootNode->getEntity(), *instance, document).root != nullptr);
    EXPECT_EQ(instance->_expandedGeneration, 1u);

    FPrefabDocument revised = document;
    for (FPrefabNode& node : revised.nodes) {
        if (node.id == "Root/Body") {
            node.components["TransformComponent"]["_position"] = {4.0f, 5.0f, 6.0f};
        }
    }
    auto reloaded = std::make_shared<AssetSlot<FPrefabDocument>>();
    reloaded->state = EAssetSlotState::Ready;
    reloaded->resource = std::make_shared<FPrefabDocument>(revised);
    reloaded->generation = 2;
    instance->prefab._handle = reloaded;

    EXPECT_EQ(refreshPrefabInstances(scene), 1u);
    EXPECT_EQ(instance->_expandedGeneration, 2u);
    Entity* body = scene.getEntityByName("Body");
    ASSERT_NE(body, nullptr);
    EXPECT_FLOAT_EQ(body->getComponent<TransformComponent>()->_position.y, 5.0f);
}

TEST_F(InstanceFixture, MaterialOverrideIsWholeTopLevelField)
{
    ensureReflectionReady();
    auto [rootNode, instance] = makeInstance(makePrefab());
    const nlohmann::json materials =
        nlohmann::json::array({makeMaterialSlot("9a4e7c2d-6b1f-4d83-a5c0-2e8f7b1d4c36")});
    instance->setOverride("Root/Body", "MeshRendererComponent", "materials", materials);
    EXPECT_TRUE(instance->hasOverride("Root/Body", "MeshRendererComponent", "materials"));

    const nlohmann::json instanceJson = serializePrefabInstanceEntity(*rootNode->getEntity(), *instance);
    const nlohmann::json* stored =
        instance->findOverride("Root/Body", "MeshRendererComponent", "materials");
    ASSERT_NE(stored, nullptr);
    EXPECT_EQ(*stored, materials);
    ASSERT_TRUE(instanceJson["overrides"].contains("Root/Body"));
    EXPECT_EQ(instanceJson["overrides"]["Root/Body"]["MeshRendererComponent"]["materials"], materials);

    PrefabInstanceComponent parsed;
    std::string error;
    ASSERT_TRUE(deserializePrefabInstanceFields(instanceJson, parsed, error)) << error;
    const nlohmann::json* parsedValue =
        parsed.findOverride("Root/Body", "MeshRendererComponent", "materials");
    ASSERT_NE(parsedValue, nullptr);
    EXPECT_EQ(*parsedValue, materials);
}

TEST_F(InstanceFixture, SceneWritesOnlyInstanceDeclarationAndChildren)
{
    ensureReflectionReady();
    FPrefabDocument document = makePrefab();
    auto [rootNode, instance] = makeInstance(document);
    ASSERT_TRUE(expandPrefabInstance(scene, *rootNode->getEntity(), *instance, document).root != nullptr);

    Entity* bodyEntity = scene.getEntityByName("Body");
    ASSERT_NE(bodyEntity, nullptr);
    Node* bodyNode = scene.getNodeByEntity(bodyEntity);
    ASSERT_NE(bodyNode, nullptr);
    Node* lampNode = scene.createNode3D("Lamp", bodyNode);
    auto* lampEntity = lampNode->getEntity();
    lampEntity->addComponent<CameraComponent>()->_fov = 27.0f;

    SceneSerializer serializer(&scene);
    const nlohmann::json sceneJson = serializer.serialize();
    ASSERT_TRUE(sceneJson.contains("entities"));
    ASSERT_EQ(sceneJson["entities"].size(), 1u);
    const auto& instanceJson = sceneJson["entities"][0];
    EXPECT_EQ(instanceJson["name"], "Hero");
    EXPECT_TRUE(instanceJson.contains("prefab"));
    ASSERT_TRUE(instanceJson.contains("children"));
    ASSERT_EQ(instanceJson["children"].size(), 1u);
    EXPECT_EQ(instanceJson["children"][0]["name"], "Lamp");
    EXPECT_EQ(instanceJson["children"][0]["parentNode"], "Root/Body");
    EXPECT_FALSE(instanceJson["children"][0].contains("PrefabNodeComponent"));

    PrefabInstanceComponent roundTripped;
    std::string error;
    ASSERT_TRUE(deserializePrefabInstanceFields(instanceJson, roundTripped, error)) << error;
    EXPECT_TRUE(roundTripped.prefab.hasAsset());
    EXPECT_EQ(roundTripped.prefab.getHint(), "Content/hero.prefab.json");

    Scene loaded("LoadedPrefab");
    Node* loadedRoot = loaded.createNode3D("Hero", loaded.getRootNode());
    auto* loadedInstance = loadedRoot->getEntity()->addComponent<PrefabInstanceComponent>();
    *loadedInstance = roundTripped;
    ASSERT_TRUE(expandPrefabInstance(loaded, *loadedRoot->getEntity(), *loadedInstance, document).root != nullptr);
    ASSERT_TRUE(deserializePrefabInstanceChildren(loaded, *loadedRoot->getEntity(), instanceJson["children"],
                                                  document, error))
        << error;
    Entity* loadedLamp = loaded.getEntityByName("Lamp");
    ASSERT_NE(loadedLamp, nullptr);
    EXPECT_EQ(loaded.getNodeByEntity(loadedLamp)->getParent(), loaded.getNodeByEntity(loaded.getEntityByName("Body")));
    EXPECT_FLOAT_EQ(loadedLamp->getComponent<CameraComponent>()->_fov, 27.0f);
}

TEST(PrefabInstanceTest, DependencyScanFindsPrefabAndInstanceComponentReferences)
{
    ensureReflectionReady();
    FPrefabDocument document = makePrefab();
    FPrefabNode visual;
    visual.id = "Root/Visual";
    visual.name = "Visual";
    visual.parent = "Root";
    visual.components["MeshRendererComponent"] = nlohmann::json::object();
    visual.components["MeshRendererComponent"]["mesh"] = {
        {"uuid", "551b4010-1b12-415f-9ed1-7aef3a15b1d1"},
        {"hint", "Builtin://Mesh/Cube"},
    };
    visual.components["MeshRendererComponent"]["materials"] = nlohmann::json::array();
    visual.components["MeshRendererComponent"]["materials"].push_back(
        makeMaterialSlot("5f1c2a7e-9d4b-4c62-8a31-0e7b4d9f2c10"));
    document.nodes.push_back(visual);
    const nlohmann::json prefabJson = serializePrefabDocumentJson(document);

    const auto prefabResult = produceAssetDependencies({"Content/hero.prefab.json", prefabJson.dump()});
    ASSERT_TRUE(prefabResult.has_value());
    bool foundMesh = false;
    bool foundMaterial = false;
    for (const auto& edge : prefabResult->edges) {
        if (edge.kind != EAssetEdgeKind::Asset) {
            continue;
        }
        foundMesh = foundMesh || edge.uuid.toString() == "551b4010-1b12-415f-9ed1-7aef3a15b1d1";
        foundMaterial = foundMaterial || edge.uuid.toString() == "5f1c2a7e-9d4b-4c62-8a31-0e7b4d9f2c10";
    }
    EXPECT_TRUE(foundMesh);
    EXPECT_TRUE(foundMaterial);

    nlohmann::json sceneJson = nlohmann::json::object();
    sceneJson["type"] = "scene";
    sceneJson["version"] = 1;
    sceneJson["entities"] = nlohmann::json::array();
    nlohmann::json instanceJson = nlohmann::json::object();
    instanceJson["id"] = 1ull;
    instanceJson["name"] = "Hero";
    instanceJson["prefab"] = {{"uuid", document.header.uuid.toString()}, {"hint", "Content/hero.prefab.json"}};
    instanceJson["overrides"] = nlohmann::json::object();
    instanceJson["overrides"]["Root/Body"] = nlohmann::json::object();
    instanceJson["overrides"]["Root/Body"]["MeshRendererComponent"] = nlohmann::json::object();
    instanceJson["overrides"]["Root/Body"]["MeshRendererComponent"]["materials"] =
        nlohmann::json::array({makeMaterialSlot("9a4e7c2d-6b1f-4d83-a5c0-2e8f7b1d4c36")});
    instanceJson["addedComponents"] = nlohmann::json::object();
    instanceJson["addedComponents"]["Root/Body"] = nlohmann::json::object();
    instanceJson["addedComponents"]["Root/Body"]["CameraComponent"] = {{"_fov", 33.0f}};
    instanceJson["children"] = nlohmann::json::array();
    instanceJson["children"].push_back({{"id", 2ull},
                                        {"name", "Lamp"},
                                        {"parentNode", "Root/Body"},
                                        {"components", nlohmann::json::object()}});
    sceneJson["entities"].push_back(instanceJson);

    const auto sceneResult = produceAssetDependencies({"Content/hero.scene.json", sceneJson.dump()});
    ASSERT_TRUE(sceneResult.has_value());
    bool foundPrefab = false;
    bool foundOverrideMaterial = false;
    for (const auto& edge : sceneResult->edges) {
        if (edge.kind != EAssetEdgeKind::Asset) {
            continue;
        }
        foundPrefab = foundPrefab || edge.uuid == document.header.uuid;
        foundOverrideMaterial =
            foundOverrideMaterial || edge.uuid.toString() == "9a4e7c2d-6b1f-4d83-a5c0-2e8f7b1d4c36";
    }
    EXPECT_TRUE(foundPrefab);
    EXPECT_TRUE(foundOverrideMaterial);
}

} // namespace

} // namespace ya
