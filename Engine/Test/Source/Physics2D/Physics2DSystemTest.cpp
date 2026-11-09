// The 2D physics system's frame contract: scene synchronization and stepping
// are separate steps, because the host runs the first on a paused frame and
// skips the second.
//
// A frozen world has to stay consistent (bodies created/destroyed, transform
// edits pushed in, teleports pushed out) without advancing, must keep the
// sub-step remainder it was interrupted with, and must not report the previous
// step's contacts as this frame's collisions. Sensors are their own Box2D event
// channel, and entity id 0 is a legal contact participant.

#include "Physics2D/Physics2DSystem.h"

#include "Core/System/VirtualFileSystem.h"
#include "Scene/Core/Scene.h"
#include "Scene/Runtime/SceneManager.h"
#include "Scene3D/Node3D.h"
#include "Scene3D/TransformComponent.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <memory>
#include <string>

namespace ya
{

namespace
{

constexpr float kStep = 1.0f / 60.0f;
// The crate falls from y=2 onto the plate at y=0.4 (sensor half-extent 0.6): the
// drop is short enough to watch step by step in a test.
constexpr float kBoxStartY = 2.0f;
constexpr float kPlateY    = 0.4f;

/// The scene the system is pointed at: one dynamic box in the air and one
/// static sensor beside it. Written to a temp file, because SceneManager
/// activates scenes through a path (the system reads the active scene's
/// registry, so it has to be a real load).
class Physics2DSystemTest : public ::testing::Test
{
  protected:
    std::unique_ptr<SceneManager>    sceneManager;
    std::unique_ptr<Physics2DSystem> physics;
    std::filesystem::path            dir;

    void SetUp() override
    {
        VirtualFileSystem::init();
        sceneManager = std::make_unique<SceneManager>();
        physics      = std::make_unique<Physics2DSystem>();
        physics->setSceneManager(sceneManager.get());
        physics->init();

        dir = std::filesystem::temp_directory_path() / "ya-physics2d-sync-test";
        std::filesystem::create_directories(dir);

        Scene scene{"Physics"};
        addBody(scene, "Box", {0.0f, kBoxStartY}, EBody2DType::Dynamic, {0.5f, 0.5f}, /*bSensor=*/false);
        addBody(scene, "Plate", {0.0f, kPlateY}, EBody2DType::Static, {0.6f, 0.6f}, /*bSensor=*/true);
        ASSERT_TRUE(sceneManager->serializeToFile((dir / "Physics.scene.json").string(), &scene));
        ASSERT_TRUE(sceneManager->loadScene((dir / "Physics.scene.json").string()));

        // The fixture's own contract: the scene it wrote is the scene the system
        // will see. A lost component here would silently test nothing.
        Scene* loaded = sceneManager->getActiveScene();
        ASSERT_NE(loaded, nullptr);
        for (const char* name : {"Box", "Plate"}) {
            Entity* entity = loaded->getEntityByName(name);
            ASSERT_NE(entity, nullptr) << name;
            ASSERT_NE(entity->tryGetComponent<RigidBody2DComponent>(), nullptr) << name;
            ASSERT_NE(entity->tryGetComponent<Collider2DComponent>(), nullptr) << name;
        }
    }

    void TearDown() override
    {
        physics.reset();
        sceneManager.reset();
        std::filesystem::remove_all(dir);
    }

    static void addBody(Scene&             scene,
                        const std::string& name,
                        glm::vec2          position,
                        EBody2DType        type,
                        glm::vec2          halfExtents,
                        bool               bSensor)
    {
        Node3D* node = scene.createNode3D(name);
        node->getEntity()->getComponent<TransformComponent>()->setPosition({position.x, position.y, 0.1f});
        auto* body = node->getEntity()->addComponent<RigidBody2DComponent>();
        body->type = type;
        auto* collider = node->getEntity()->addComponent<Collider2DComponent>();
        collider->shape   = ECollider2DShape::Box;
        collider->size    = halfExtents;
        collider->bSensor = bSensor;
    }

    [[nodiscard]] TransformComponent* transformOf(const std::string& name)
    {
        Scene*  scene  = sceneManager->getActiveScene();
        Entity* entity = scene ? scene->getEntityByName(name) : nullptr;
        return entity ? entity->tryGetComponent<TransformComponent>() : nullptr;
    }

    [[nodiscard]] static uint32_t entityId(Scene& scene, const std::string& name)
    {
        Entity* entity = scene.getEntityByName(name);
        return entity ? static_cast<uint32_t>(entity->getHandle()) : 0;
    }
};

} // namespace

TEST_F(Physics2DSystemTest, SceneSyncCreatesBodiesAndPushesEditsBothWays)
{
    Scene* scene = sceneManager->getActiveScene();
    ASSERT_NE(scene, nullptr);

    // Nothing has stepped yet, so no body exists: a body-side edit is a no-op
    // until scene synchronization has created it.
    physics->setBodyPosition(entityId(*scene, "Box"), {3.0f, 3.0f});
    ASSERT_NE(transformOf("Box"), nullptr);
    EXPECT_FLOAT_EQ(transformOf("Box")->getPosition().x, 0.0f) << "no body yet, nothing to move";

    // Scene synchronization builds the bodies and syncs both directions. The
    // transform edit above is pushed into the fresh body, so the writeback
    // keeps it.
    physics->syncSceneState();
    EXPECT_FLOAT_EQ(transformOf("Box")->getPosition().x, 0.0f);
    EXPECT_FLOAT_EQ(transformOf("Box")->getPosition().y, 2.0f);

    // A body-side teleport is visible on the transform without any step.
    physics->setBodyPosition(entityId(*scene, "Box"), {3.0f, 3.0f});
    physics->syncSceneState();
    EXPECT_FLOAT_EQ(transformOf("Box")->getPosition().x, 3.0f);
    EXPECT_FLOAT_EQ(transformOf("Box")->getPosition().y, 3.0f);
    // z is the authoring depth and belongs to the transform, not the body.
    EXPECT_FLOAT_EQ(transformOf("Box")->getPosition().z, 0.1f);
}

TEST_F(Physics2DSystemTest, SensorContactWithEntityZeroBeginsAndEnds)
{
    Scene* scene = sceneManager->getActiveScene();
    ASSERT_NE(scene, nullptr);

    // Scene serialization skips scene_root, so the loaded scene starts at entt
    // id 0; which of the two entities gets it depends on the serializer's UUID
    // order. Whichever it is, the contact must not be filtered out by a
    // "0 means missing" test -- and one of the two is guaranteed to be id 0.
    const uint32_t boxId   = entityId(*scene, "Box");
    const uint32_t plateId = entityId(*scene, "Plate");
    ASSERT_TRUE(boxId == 0u || plateId == 0u) << "fixture must exercise the legal id 0 participant";
    ASSERT_NE(boxId, plateId);

    physics->syncSceneState();
    const float restingY = transformOf("Box")->getPosition().y;
    EXPECT_TRUE(physics->contacts().empty()) << "no step has run yet";

    // The crate falls through the sensor. Sensor begin and end are both
    // reported, and both contacts include entity id 0.
    bool bSawBegin = false;
    bool bSawEnd   = false;
    for (int i = 0; i < 180 && !(bSawBegin && bSawEnd); ++i) {
        physics->onUpdate(kStep);
        for (const Contact2D& contact : physics->contacts()) {
            if (!contact.involves(boxId) || !contact.involves(plateId)) {
                continue;
            }
            if (contact.bBegan) {
                bSawBegin = true;
            } else {
                bSawEnd = true;
            }
        }
    }
    EXPECT_TRUE(bSawBegin) << "sensor begin involving entity 0 was dropped";
    EXPECT_TRUE(bSawEnd) << "sensor end involving entity 0 was dropped";
    EXPECT_LT(transformOf("Box")->getPosition().y, restingY) << "the crate should have fallen";

    // A frame that does not step reports no contacts: the list belongs to a
    // step, and a paused scene must not hand out the previous step's list.
    physics->syncSceneState();
    EXPECT_TRUE(physics->contacts().empty());
}

TEST_F(Physics2DSystemTest, TheSubStepRemainderSurvivesAPausedFrame)
{
    Scene* scene = sceneManager->getActiveScene();
    ASSERT_NE(scene, nullptr);
    physics->syncSceneState();
    const float startY = transformOf("Box")->getPosition().y;

    // Half a step, then a paused frame, then the other half: the two halves add
    // up to one step, so the pause neither swallowed the remainder nor replayed
    // it. Without a pause this is the same as two consecutive frames.
    physics->onUpdate(0.5f * kStep);
    EXPECT_FLOAT_EQ(transformOf("Box")->getPosition().y, startY) << "half a step has not stepped yet";
    physics->syncSceneState();
    physics->onUpdate(0.5f * kStep);
    EXPECT_LT(transformOf("Box")->getPosition().y, startY)
        << "the remainder from before the pause completed the step";
}

TEST_F(Physics2DSystemTest, SceneSwitchDropsOldBodies)
{
    Scene* oldScene = sceneManager->getActiveScene();
    ASSERT_NE(oldScene, nullptr);
    physics->syncSceneState();

    // Unload the scene without a step: the destroy broadcast must clear bodies
    // and contacts, or the next scene's sync would keep the old world alive.
    ASSERT_TRUE(sceneManager->unloadScene());
    EXPECT_EQ(sceneManager->getActiveScene(), nullptr);
    physics->syncSceneState();
    EXPECT_TRUE(physics->contacts().empty());

    auto next = std::make_shared<Scene>("Next");
    addBody(*next, "Box", {1.0f, 1.0f}, EBody2DType::Dynamic, {0.5f, 0.5f}, /*bSensor=*/false);
    ASSERT_TRUE(sceneManager->activateScene(next));
    Scene* nextScene = sceneManager->getActiveScene();
    ASSERT_NE(nextScene, nullptr);

    // The new scene's body is built from its own transform, not the old body.
    physics->syncSceneState();
    EXPECT_FLOAT_EQ(transformOf("Box")->getPosition().x, 1.0f);
    EXPECT_FLOAT_EQ(transformOf("Box")->getPosition().y, 1.0f);
    EXPECT_TRUE(physics->contacts().empty());
}

TEST_F(Physics2DSystemTest, DestroyingAnEntityDropsItsShapeOwner)
{
    Scene* scene = sceneManager->getActiveScene();
    ASSERT_NE(scene, nullptr);
    Entity* box = scene->getEntityByName("Box");
    ASSERT_NE(box, nullptr);
    const uint32_t boxId = entityId(*scene, "Box");
    const uint32_t plateId = entityId(*scene, "Plate");

    physics->syncSceneState();
    // Get the crate into the sensor first, so the destroyed visitor has a live
    // overlap whose end event Box2D may report after the body is gone.
    bool bSawBegin = false;
    for (int i = 0; i < 120 && !bSawBegin; ++i) {
        physics->onUpdate(kStep);
        for (const Contact2D& contact : physics->contacts()) {
            bSawBegin = contact.bBegan && contact.involves(boxId) && contact.involves(plateId);
            if (bSawBegin) {
                break;
            }
        }
    }
    ASSERT_TRUE(bSawBegin) << "the crate never reached the sensor";

    scene->destroyEntity(box);
    physics->syncSceneState();
    // The body and its shape-owner entries are gone. A leftover owner would
    // turn a later sensor end event for the dead visitor into a contact that
    // names an entity the scene no longer has.
    physics->onUpdate(kStep);
    EXPECT_TRUE(physics->contacts().empty());
}

} // namespace ya