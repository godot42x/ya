#include "GameEditor/UI/Ops/EditorComponentUndo.h"

#include "GameEditor/UI/Ops/EditorComponentOps.h"

#include "ECS/Component.h"
#include "ECS/Entity.h"
#include "ECS/SceneBus.h"
#include "ECS/Systems/Components/CameraComponent.h"
#include "GUI/Binding/UndoStack.h"
#include "Hierarchy/Node.h"
#include "Scene/Core/Scene.h"

#include <gtest/gtest.h>

#include <random>

namespace ya
{
namespace
{

/// A camera with values a default-constructed one does not have: an "empty component came back"
/// implementation passes a default-only test, so every case below writes the fields first.
void authorCamera(CameraComponent& camera)
{
    camera.bPrimary           = true;
    camera._fixedAspectRatio  = true;
    camera._projection        = ECameraProjection::Orthographic;
    camera._fov               = 73.5f;
    camera._orthoHalfHeight   = 3.25f;
    camera._pixelPerfect      = true;
    camera._pixelsPerUnit     = 8.0f;
    camera._referenceHeightPx = 320.0f;
    camera._aspectRatio       = 4.0f / 3.0f;
    camera._nearClip          = 0.125f;
    camera._farClip           = 912.0f;
    camera._distance          = 12.0f;
    camera._focusPoint        = glm::vec3(1.0f, 2.0f, 3.0f);
}

void expectAuthoredCamera(const CameraComponent& camera)
{
    EXPECT_TRUE(camera.bPrimary);
    EXPECT_TRUE(camera._fixedAspectRatio);
    EXPECT_EQ(camera._projection, ECameraProjection::Orthographic);
    EXPECT_FLOAT_EQ(camera._fov, 73.5f);
    EXPECT_FLOAT_EQ(camera._orthoHalfHeight, 3.25f);
    EXPECT_TRUE(camera._pixelPerfect);
    EXPECT_FLOAT_EQ(camera._pixelsPerUnit, 8.0f);
    EXPECT_FLOAT_EQ(camera._referenceHeightPx, 320.0f);
    EXPECT_FLOAT_EQ(camera._aspectRatio, 4.0f / 3.0f);
    EXPECT_FLOAT_EQ(camera._nearClip, 0.125f);
    EXPECT_FLOAT_EQ(camera._farClip, 912.0f);
    EXPECT_FLOAT_EQ(camera._distance, 12.0f);
    EXPECT_FLOAT_EQ(camera._focusPoint.x, 1.0f);
    EXPECT_FLOAT_EQ(camera._focusPoint.y, 2.0f);
    EXPECT_FLOAT_EQ(camera._focusPoint.z, 3.0f);
}

Entity* makeEntity(Scene& scene, const char* name)
{
    Node* node = scene.createNode3D(name);
    return node ? node->getEntity() : nullptr;
}

} // namespace

TEST(EditorComponentUndoTest, RemoveUndoRestoresEveryField)
{
    Scene scene("RemoveUndo");
    Entity* entity = makeEntity(scene, "Camera");
    ASSERT_NE(entity, nullptr);
    ASSERT_TRUE(addAuthoringComponent({entity}, type_index_v<CameraComponent>));
    authorCamera(*entity->getComponent<CameraComponent>());

    UndoStack undo;
    int       changed = 0;
    auto      onChanged = [&changed]() { ++changed; };
    ASSERT_TRUE(removeAuthoringComponentUndoable(scene, {entity}, type_index_v<CameraComponent>,
                                                 &undo, onChanged));
    EXPECT_FALSE(entity->hasComponent<CameraComponent>());
    EXPECT_EQ(undo.undoCount(), 1u);
    EXPECT_GT(changed, 0);

    ASSERT_TRUE(undo.undo());
    ASSERT_TRUE(entity->hasComponent<CameraComponent>());
    expectAuthoredCamera(*entity->getComponent<CameraComponent>());
    EXPECT_EQ(entity->getComponent<CameraComponent>()->getOwner(), entity);

    ASSERT_TRUE(undo.redo());
    EXPECT_FALSE(entity->hasComponent<CameraComponent>());
    ASSERT_TRUE(undo.undo());
    ASSERT_TRUE(entity->hasComponent<CameraComponent>());
    expectAuthoredCamera(*entity->getComponent<CameraComponent>());
}

TEST(EditorComponentUndoTest, MultiSelectRemoveIsOneUndoStep)
{
    Scene   scene("Multi");
    Entity* first  = makeEntity(scene, "First");
    Entity* second = makeEntity(scene, "Second");
    ASSERT_NE(first, nullptr);
    ASSERT_NE(second, nullptr);
    ASSERT_TRUE(addAuthoringComponent({first, second}, type_index_v<CameraComponent>));
    authorCamera(*first->getComponent<CameraComponent>());
    second->getComponent<CameraComponent>()->_fov         = 12.0f;
    second->getComponent<CameraComponent>()->_farClip     = 33.0f;
    second->getComponent<CameraComponent>()->bPrimary     = false;

    UndoStack undo;
    ASSERT_TRUE(removeAuthoringComponentUndoable(scene, {first, second}, type_index_v<CameraComponent>,
                                                 &undo, {}));
    EXPECT_FALSE(first->hasComponent<CameraComponent>());
    EXPECT_FALSE(second->hasComponent<CameraComponent>());
    // One user action, one step: two commands would make the user press undo twice.
    EXPECT_EQ(undo.undoCount(), 1u);

    ASSERT_TRUE(undo.undo());
    ASSERT_TRUE(first->hasComponent<CameraComponent>());
    ASSERT_TRUE(second->hasComponent<CameraComponent>());
    expectAuthoredCamera(*first->getComponent<CameraComponent>());
    EXPECT_FLOAT_EQ(second->getComponent<CameraComponent>()->_fov, 12.0f);
    EXPECT_FLOAT_EQ(second->getComponent<CameraComponent>()->_farClip, 33.0f);
    EXPECT_FALSE(second->getComponent<CameraComponent>()->bPrimary);
}

TEST(EditorComponentUndoTest, AddUndoRemovesWhatTheCallCreatedAndRedoRebuildsIt)
{
    Scene   scene("AddUndo");
    Entity* entity = makeEntity(scene, "Plain");
    ASSERT_NE(entity, nullptr);
    EXPECT_FALSE(entity->hasComponent<CameraComponent>());

    UndoStack undo;
    ASSERT_TRUE(addAuthoringComponentUndoable(scene, {entity}, type_index_v<CameraComponent>, &undo, {}));
    EXPECT_TRUE(entity->hasComponent<CameraComponent>());
    EXPECT_EQ(undo.undoCount(), 1u);

    ASSERT_TRUE(undo.undo());
    EXPECT_FALSE(entity->hasComponent<CameraComponent>());

    ASSERT_TRUE(undo.redo());
    ASSERT_TRUE(entity->hasComponent<CameraComponent>());
    // Rebuilt through the creation funnel, so it knows its owner again.
    EXPECT_EQ(entity->getComponent<CameraComponent>()->getOwner(), entity);
}

TEST(EditorComponentUndoTest, RestorePublishesTheSceneFunnelsInsteadOfWritingTheRegistry)
{
    Scene   scene("Funnels");
    Entity* entity = makeEntity(scene, "Camera");
    ASSERT_NE(entity, nullptr);
    ASSERT_TRUE(addAuthoringComponent({entity}, type_index_v<CameraComponent>));
    authorCamera(*entity->getComponent<CameraComponent>());

    int  added = 0;
    int  removed = 0;
    auto addedHandle = SceneBus::get().onComponentAdded.addLambda(
        [&added](entt::registry&, const entt::entity, type_index_t type) {
            if (type == type_index_v<CameraComponent>) {
                ++added;
            }
        });
    auto removedHandle = SceneBus::get().onComponentRemoved.addLambda(
        [&removed](entt::registry&, const entt::entity, type_index_t type) {
            if (type == type_index_v<CameraComponent>) {
                ++removed;
            }
        });

    UndoStack undo;
    ASSERT_TRUE(removeAuthoringComponentUndoable(scene, {entity}, type_index_v<CameraComponent>,
                                                 &undo, {}));
    EXPECT_EQ(removed, 1);
    EXPECT_EQ(added, 0);

    ASSERT_TRUE(undo.undo());
    EXPECT_EQ(removed, 1);
    // The resurrected instance announced itself: a subscriber that caches per-component work hears
    // about it exactly like a component the user added by hand.
    EXPECT_EQ(added, 1);

    SceneBus::get().onComponentAdded.remove(addedHandle);
    SceneBus::get().onComponentRemoved.remove(removedHandle);
}

TEST(EditorComponentUndoTest, RemoveOnlyTouchesEntitiesThatHaveTheComponent)
{
    Scene   scene("Partial");
    Entity* withOne   = makeEntity(scene, "With");
    Entity* withoutOne = makeEntity(scene, "Without");
    ASSERT_NE(withOne, nullptr);
    ASSERT_NE(withoutOne, nullptr);
    ASSERT_TRUE(addAuthoringComponent({withOne}, type_index_v<CameraComponent>));
    authorCamera(*withOne->getComponent<CameraComponent>());

    UndoStack undo;
    ASSERT_TRUE(removeAuthoringComponentUndoable(scene, {withOne, withoutOne},
                                                 type_index_v<CameraComponent>, &undo, {}));
    EXPECT_EQ(undo.undoCount(), 1u);

    ASSERT_TRUE(undo.undo());
    ASSERT_TRUE(withOne->hasComponent<CameraComponent>());
    EXPECT_FALSE(withoutOne->hasComponent<CameraComponent>());
    expectAuthoredCamera(*withOne->getComponent<CameraComponent>());
}

TEST(EditorComponentUndoTest, UndoAfterTheEntityIsGoneDoesNotResurrectAnything)
{
    Scene   scene("Destroyed");
    Entity* entity = makeEntity(scene, "Camera");
    ASSERT_NE(entity, nullptr);
    ASSERT_TRUE(addAuthoringComponent({entity}, type_index_v<CameraComponent>));
    authorCamera(*entity->getComponent<CameraComponent>());

    const uint64_t uuid = entity->getComponent<IDComponent>()->_id.value;
    UndoStack      undo;
    ASSERT_TRUE(removeAuthoringComponentUndoable(scene, {entity}, type_index_v<CameraComponent>,
                                                 &undo, {}));
    if (Node* node = scene.getNodeByEntity(entity)) {
        scene.destroyNode(node);
    }
    ASSERT_EQ(scene.getEntityByUUID(uuid), nullptr);

    // Replay resolves entities by UUID and skips a missing one: the stack still had a command to
    // run (undo() is about the stack), but the scene must not gain a component on a dead entity.
    (void)undo.undo();
    EXPECT_EQ(scene.getEntityByUUID(uuid), nullptr);
}

TEST(EditorComponentUndoTest, RandomizedFieldRoundTrip)
{
    Scene   scene("RandomRoundTrip");
    Entity* entity = makeEntity(scene, "Camera");
    ASSERT_NE(entity, nullptr);
    ASSERT_TRUE(addAuthoringComponent({entity}, type_index_v<CameraComponent>));

    std::mt19937                          rng(0xC0FFEE);
    std::uniform_real_distribution<float> dist(-1000.0f, 1000.0f);
    for (int iteration = 0; iteration < 32; ++iteration) {
        auto* camera = entity->getComponent<CameraComponent>();
        ASSERT_NE(camera, nullptr);
        camera->_fov             = dist(rng);
        camera->_orthoHalfHeight = dist(rng);
        camera->_nearClip        = dist(rng);
        camera->_farClip         = dist(rng);
        camera->_distance        = dist(rng);
        camera->_focusPoint      = glm::vec3(dist(rng), dist(rng), dist(rng));
        camera->_pixelPerfect    = (iteration % 2) == 0;
        const CameraComponent expected = *camera;

        UndoStack undo;
        ASSERT_TRUE(removeAuthoringComponentUndoable(scene, {entity}, type_index_v<CameraComponent>,
                                                     &undo, {}));
        ASSERT_TRUE(undo.undo());
        auto* restored = entity->getComponent<CameraComponent>();
        ASSERT_NE(restored, nullptr);
        EXPECT_FLOAT_EQ(restored->_fov, expected._fov);
        EXPECT_FLOAT_EQ(restored->_orthoHalfHeight, expected._orthoHalfHeight);
        EXPECT_FLOAT_EQ(restored->_nearClip, expected._nearClip);
        EXPECT_FLOAT_EQ(restored->_farClip, expected._farClip);
        EXPECT_FLOAT_EQ(restored->_distance, expected._distance);
        EXPECT_FLOAT_EQ(restored->_focusPoint.x, expected._focusPoint.x);
        EXPECT_FLOAT_EQ(restored->_focusPoint.y, expected._focusPoint.y);
        EXPECT_FLOAT_EQ(restored->_focusPoint.z, expected._focusPoint.z);
        EXPECT_EQ(restored->_pixelPerfect, expected._pixelPerfect);
        EXPECT_EQ(restored->getOwner(), entity);
    }
}

} // namespace ya
