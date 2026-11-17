#include "GameEditor/UI/Ops/EditorHierarchyOps.h"

#include "ECS/Component.h"
#include "ECS/Entity.h"
#include "Hierarchy/Node.h"
#include "Scene3D/CompanionRegistry.h"
#include "Scene/Core/Scene.h"

#include <gtest/gtest.h>

#include <string>

namespace ya
{

namespace
{

uint64_t entityUuidOrFail(const Entity* entity)
{
    EXPECT_NE(entity, nullptr);
    if (!entity) {
        return 0;
    }
    const auto* id = entity->getComponent<IDComponent>();
    EXPECT_NE(id, nullptr);
    return id ? id->_id.value : 0;
}

} // namespace

namespace
{

/// Mark `node`'s entity as a host-generated companion, the way
/// CompanionManager does for a camera body.
void markAsCompanion(Node* node)
{
    ASSERT_NE(node, nullptr);
    Entity* entity = node ? node->getEntity() : nullptr;
    ASSERT_NE(entity, nullptr);
    if (entity) {
        entity->addComponent<CompanionInstanceComponent>();
    }
}

} // namespace

TEST(EditorHierarchyOpsTest, InstanceChildPredicateTracksCompanionMarker)
{
    Scene scene("Test");
    Node* root  = scene.createNode("Model");
    Node* plain = scene.createNode("Empty", root);
    Node* mesh  = scene.createNode("Mesh_0", root);
    markAsCompanion(mesh);

    EXPECT_FALSE(editorIsInstanceChild(root->getEntity()));
    EXPECT_FALSE(editorIsInstanceChild(plain->getEntity()));
    EXPECT_TRUE(editorIsInstanceChild(mesh->getEntity()));
    EXPECT_FALSE(editorIsInstanceChild(nullptr));
}

// Regression: the Inspector's instance notice used to probe one component
// unconditionally, so selecting any ordinary entity -- a camera, a light, an
// empty -- aborted the editor on the `Entity::getComponent` presence assert.
// Every non-companion entity must produce "nothing to say" instead.
TEST(EditorHierarchyOpsTest, InstanceNoticeIsEmptyForEntitiesWithoutACompanion)
{
    Scene scene("Test");
    Node* camera = scene.createNode3D("Camera");
    Node* light  = scene.createNode3D("Light");
    Node* empty  = scene.createNode("Empty");

    EXPECT_TRUE(camera);

    EXPECT_TRUE(editorInstanceNotice(scene, camera->getEntity()).empty());
    EXPECT_TRUE(editorInstanceNotice(scene, light->getEntity()).empty());
    EXPECT_TRUE(editorInstanceNotice(scene, empty->getEntity()).empty());
    EXPECT_TRUE(editorInstanceNotice(scene, nullptr).empty());
}

// The notice explains a companion-shaped selection by naming its host: the
// host is the only entity whose edits survive, so it is where the user must go.
TEST(EditorHierarchyOpsTest, InstanceNoticeNamesTheHostOfACompanion)
{
    Scene scene("Test");
    Node* host = scene.createNode3D("Camera");
    Node* body = scene.createNode3D("Camera_CameraBody", host);
    markAsCompanion(body);

    const std::string hostNotice = editorInstanceNotice(scene, host->getEntity());
    EXPECT_TRUE(hostNotice.empty());

    const std::string bodyNotice = editorInstanceNotice(scene, body->getEntity());
    EXPECT_FALSE(bodyNotice.empty());
    EXPECT_NE(bodyNotice.find("Camera"), std::string::npos);
    EXPECT_EQ(bodyNotice.find("Camera_CameraBody"), std::string::npos);
}

TEST(EditorHierarchyOpsTest, ResolveInstanceRootWalksPastManagedAncestors)
{
    Scene scene("Test");
    Node* model = scene.createNode("Model");
    Node* meshA = scene.createNode("Mesh_0", model);
    Node* meshB = scene.createNode("Mesh_1", model);
    markAsCompanion(meshA);
    markAsCompanion(meshB);

    // The instance root is the first unmanaged ancestor, not the direct parent
    // and not the mesh the ray happened to hit.
    EXPECT_EQ(editorResolveInstanceRoot(scene, meshA->getEntity()), model->getEntity());
    EXPECT_EQ(editorResolveInstanceRoot(scene, meshB->getEntity()), model->getEntity());

    // Unmanaged entities resolve to themselves, including the root.
    EXPECT_EQ(editorResolveInstanceRoot(scene, model->getEntity()), model->getEntity());

    Node* standalone = scene.createNode("Standalone");
    EXPECT_EQ(editorResolveInstanceRoot(scene, standalone->getEntity()), standalone->getEntity());
    EXPECT_EQ(editorResolveInstanceRoot(scene, nullptr), nullptr);
}

TEST(EditorHierarchyOpsTest, ResolveInstanceRootSkipsNestedManagedLevels)
{
    Scene scene("Test");
    Node* model = scene.createNode("Model");
    Node* group = scene.createNode("Group", model);
    Node* leaf  = scene.createNode("Leaf", group);
    markAsCompanion(group);
    markAsCompanion(leaf);

    EXPECT_EQ(editorResolveInstanceRoot(scene, leaf->getEntity()), model->getEntity());
}

TEST(EditorHierarchyOpsTest, UnmanagedChildOfInstanceChildResolvesToItself)
{
    // An object the author parented under a generated mesh is authored state:
    // resolving it to the model root would make it impossible to select.
    Scene scene("Test");
    Node* model = scene.createNode("Model");
    Node* mesh  = scene.createNode("Mesh_0", model);
    markAsCompanion(mesh);
    Node* attached = scene.createNode("Attached", mesh);

    EXPECT_EQ(editorResolveInstanceRoot(scene, attached->getEntity()), attached->getEntity());
}

TEST(EditorHierarchyOpsTest, RejectsReorderingInstanceChildren)
{
    Scene scene("Test");
    Node* model  = scene.createNode("Model");
    Node* mesh   = scene.createNode("Mesh_0", model);
    Node* sibling = scene.createNode("Sibling", model);
    markAsCompanion(mesh);

    const std::string meshId    = editorHierarchyEntityIdKey(entityUuidOrFail(mesh->getEntity()));
    const std::string siblingId = editorHierarchyEntityIdKey(entityUuidOrFail(sibling->getEntity()));

    EXPECT_EQ(moveEditorHierarchyEntity(scene, meshId, siblingId, 0), nullptr);
    EXPECT_EQ(model->getChild(0), mesh);
}

TEST(EditorHierarchyOpsTest, RejectsParentingIntoInstanceChildren)
{
    // Dropping into a generated mesh would hand the object to a subtree that the
    // next instantiation destroys.
    Scene scene("Test");
    Node* model      = scene.createNode("Model");
    Node* mesh       = scene.createNode("Mesh_0", model);
    Node* standalone = scene.createNode("Standalone");
    markAsCompanion(mesh);

    const std::string meshId       = editorHierarchyEntityIdKey(entityUuidOrFail(mesh->getEntity()));
    const std::string standaloneId = editorHierarchyEntityIdKey(entityUuidOrFail(standalone->getEntity()));

    EXPECT_EQ(moveEditorHierarchyEntity(scene, standaloneId, meshId, 1), nullptr);
    EXPECT_EQ(mesh->getChildCount(), 0u);
    EXPECT_EQ(standalone->getParent(), scene.getRootNode());
}

TEST(EditorHierarchyOpsTest, MoveEntityBeforeSiblingReordersChildren)
{
    Scene scene("Test");
    Node* parent = scene.createNode("Parent");
    Node* first  = scene.createNode("First", parent);
    Node* second = scene.createNode("Second", parent);

    const std::string firstId  = editorHierarchyEntityIdKey(entityUuidOrFail(first->getEntity()));
    const std::string secondId = editorHierarchyEntityIdKey(entityUuidOrFail(second->getEntity()));

    Entity* moved = moveEditorHierarchyEntity(scene, secondId, firstId, 0);
    ASSERT_EQ(moved, second->getEntity());
    ASSERT_EQ(parent->getChildCount(), 2u);
    EXPECT_EQ(parent->getChild(0), second);
    EXPECT_EQ(parent->getChild(1), first);
}

TEST(EditorHierarchyOpsTest, RejectsUiEntryIds)
{
    Scene scene("Test");
    Node* node = scene.createNode("Node");
    const std::string entityId = editorHierarchyEntityIdKey(entityUuidOrFail(node->getEntity()));

    EXPECT_EQ(moveEditorHierarchyEntity(scene, "ui:entry", entityId, 1), nullptr);
    EXPECT_EQ(moveEditorHierarchyEntity(scene, entityId, "ui-root", 1), nullptr);
}

} // namespace ya
