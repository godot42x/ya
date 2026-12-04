#include "ECS/Component/2D/BillboardComponent.h"
#include "ECS/Component/3D/EnvironmentLightingComponent.h"
#include "ECS/Component/3D/SkyboxComponent.h"
#include "ECS/Systems/Components/TerrainComponent.h"
#include "Core/Reflection/Reflection.h"
#include "Render3D/EnvironmentLighting/EnvironmentLightingProcessor.h"
#include "Render3D/Material/MaterialFactory.h"
#include "Render3D/Material/MaterialRegistration.h"
#include "Render3D/Services/GameplayResourceBinding.h"
#include "Render3D/Terrain/TerrainProcessor.h"
#include "Scene/Core/Scene.h"

#include <gtest/gtest.h>

#include <new>
#include <vector>

namespace ya
{
namespace
{

/// The derived-resource processors take the Scene as an argument and keep one
/// Scene's resolve work per Scene. These cases pin the two halves of that
/// contract, because the previous "the Scene prepared last" slot had neither:
/// preparing a second Scene dropped the first Scene's work, and an entity id
/// was only ever meaningful against whichever Scene happened to be pending.
TEST(SceneDerivedStateTest, PreparingASecondSceneKeepsTheFirstScenesSkyboxWork)
{
    Scene sceneA("A");
    Scene sceneB("B");

    // The same entt id in both Scenes: work keyed by entity alone would make
    // these two one entry.
    const auto entityA = sceneA.getRegistry().create();
    const auto entityB = sceneB.getRegistry().create();
    ASSERT_EQ(entityA, entityB);
    sceneA.getRegistry().emplace<SkyboxComponent>(entityA);
    sceneB.getRegistry().emplace<SkyboxComponent>(entityB);

    EnvironmentLightingProcessor lighting;
    lighting.prepareScenes(std::vector<Scene*>{&sceneA, &sceneB}, 0.0f);

    const auto* workA = lighting.findSceneWork(sceneA);
    const auto* workB = lighting.findSceneWork(sceneB);
    ASSERT_NE(workA, nullptr);
    ASSERT_NE(workB, nullptr);

    const auto* skyboxA = workA->findSkyboxState(entityA);
    const auto* skyboxB = workB->findSkyboxState(entityB);
    ASSERT_NE(skyboxA, nullptr);
    ASSERT_NE(skyboxB, nullptr);
    EXPECT_NE(skyboxA, skyboxB);
}

TEST(SceneDerivedStateTest, ASceneTheTickStopsPreparingLosesItsSkyboxWork)
{
    Scene sceneA("A");
    Scene sceneB("B");
    const auto entityA = sceneA.getRegistry().create();
    const auto entityB = sceneB.getRegistry().create();
    sceneA.getRegistry().emplace<SkyboxComponent>(entityA);
    sceneB.getRegistry().emplace<SkyboxComponent>(entityB);

    EnvironmentLightingProcessor lighting;
    lighting.prepareScenes(std::vector<Scene*>{&sceneA, &sceneB}, 0.0f);
    ASSERT_NE(lighting.findSceneWork(sceneA), nullptr);

    lighting.prepareScenes(std::vector<Scene*>{&sceneB}, 0.0f);

    EXPECT_EQ(lighting.findSceneWork(sceneA), nullptr);
    EXPECT_NE(lighting.findSceneWork(sceneB), nullptr);
}

TEST(SceneDerivedStateTest, PreparingASecondSceneKeepsTheFirstScenesTerrainWork)
{
    Scene sceneA("A");
    Scene sceneB("B");
    const auto entityA = sceneA.getRegistry().create();
    const auto entityB = sceneB.getRegistry().create();
    sceneA.getRegistry().emplace<TerrainComponent>(entityA);
    sceneB.getRegistry().emplace<TerrainComponent>(entityB);

    TerrainProcessor terrain;
    terrain.prepareScenes(std::vector<Scene*>{&sceneA}, 0.0f);

    const auto* seededA = terrain.findTerrainState(sceneA, entityA);
    ASSERT_NE(seededA, nullptr);

    terrain.prepareScenes(std::vector<Scene*>{&sceneA, &sceneB}, 0.0f);

    // The same state object, not a re-seed: the second Scene did not take it.
    EXPECT_EQ(terrain.findTerrainState(sceneA, entityA), seededA);
    EXPECT_NE(terrain.findTerrainState(sceneB, entityB), nullptr);
}

/// A Scene switch destroys the outgoing Scene and loads the next one, and on
/// this allocator the incoming Scene lands in the storage the outgoing one
/// just released. Work recorded against that address is inherited by an
/// instance that never seeded its own components, so its terrain never
/// resolves. The instance id is what tells the two apart.
TEST(SceneDerivedStateTest, ASceneReusingItsPredecessorsAddressSeedsItsOwnTerrain)
{
    alignas(Scene) unsigned char storage[sizeof(Scene)];

    auto* first = ::new (static_cast<void*>(storage)) Scene("first");
    // The terrain entity differs per Scene, so an inherited state answers
    // for an entity this Scene never created.
    (void)first->getRegistry().create();
    const auto firstEntity = first->getRegistry().create();
    first->getRegistry().emplace<TerrainComponent>(firstEntity);

    TerrainProcessor terrain;
    terrain.prepareScenes(std::vector<Scene*>{first}, 0.0f);
    EXPECT_NE(terrain.findTerrainState(*first, firstEntity), nullptr);
    first->~Scene();

    auto* second = ::new (static_cast<void*>(storage)) Scene("second");
    EXPECT_EQ(static_cast<const void*>(first), static_cast<const void*>(second));
    const auto secondEntity = second->getRegistry().create();
    second->getRegistry().emplace<TerrainComponent>(secondEntity);

    terrain.prepareScenes(std::vector<Scene*>{second}, 0.0f);

    const auto* state = terrain.findTerrainState(*second, secondEntity);
    EXPECT_NE(state, nullptr);
    if (state) {
        EXPECT_EQ(state->lastDirtyReason, "scene seed");
    }
    // Nothing the dead Scene left behind is reachable through this one.
    EXPECT_EQ(terrain.findTerrainState(*second, firstEntity), nullptr);

    second->~Scene();
}

/// The same allocator behaviour on the skybox channel: a Scene that lands where a
/// destroyed one stood must seed its own components rather than answer with the
/// dead Scene's work.
TEST(SceneDerivedStateTest, ASceneReusingItsPredecessorsAddressSeedsItsOwnSkybox)
{
    alignas(Scene) unsigned char storage[sizeof(Scene)];

    auto* first = ::new (static_cast<void*>(storage)) Scene("first");
    (void)first->getRegistry().create();
    const auto firstEntity = first->getRegistry().create();
    first->getRegistry().emplace<SkyboxComponent>(firstEntity);

    EnvironmentLightingProcessor lighting;
    lighting.prepareScenes(std::vector<Scene*>{first}, 0.0f);
    EXPECT_NE(lighting.findSceneWork(*first), nullptr);
    first->~Scene();

    auto* second = ::new (static_cast<void*>(storage)) Scene("second");
    EXPECT_EQ(static_cast<const void*>(first), static_cast<const void*>(second));
    const auto secondEntity = second->getRegistry().create();
    second->getRegistry().emplace<SkyboxComponent>(secondEntity);

    lighting.prepareScenes(std::vector<Scene*>{second}, 0.0f);

    const auto* work = lighting.findSceneWork(*second);
    ASSERT_NE(work, nullptr);
    const auto* skybox = work->findSkyboxState(secondEntity);
    EXPECT_NE(skybox, nullptr);
    if (skybox) {
        EXPECT_EQ(skybox->lastDirtyReason, "scene seed");
    }
    // The dead Scene's entity is not resurrected by the work that moved here.
    EXPECT_EQ(work->findSkyboxState(firstEntity), nullptr);

    second->~Scene();
}

/// The environment-lighting channel resolves irradiance and prefilter maps per
/// Scene as well, and it seeds through the same pass. A Scene landing on a dead
/// address must rebuild those states from its own components instead of
/// inheriting a DependencyState that was already settled by the dead Scene.
TEST(SceneDerivedStateTest, ASceneReusingItsPredecessorsAddressSeedsItsOwnEnvironmentLighting)
{
    alignas(Scene) unsigned char storage[sizeof(Scene)];

    auto* first = ::new (static_cast<void*>(storage)) Scene("first");
    (void)first->getRegistry().create();
    const auto firstEntity = first->getRegistry().create();
    first->getRegistry().emplace<EnvironmentLightingComponent>(firstEntity);

    EnvironmentLightingProcessor lighting;
    lighting.prepareScenes(std::vector<Scene*>{first}, 0.0f);
    const auto* firstWork = lighting.findSceneWork(*first);
    ASSERT_NE(firstWork, nullptr);
    ASSERT_NE(firstWork->findEnvironmentLightingState(firstEntity), nullptr);
    first->~Scene();

    auto* second = ::new (static_cast<void*>(storage)) Scene("second");
    EXPECT_EQ(static_cast<const void*>(first), static_cast<const void*>(second));
    const auto secondEntity = second->getRegistry().create();
    second->getRegistry().emplace<EnvironmentLightingComponent>(secondEntity);

    lighting.prepareScenes(std::vector<Scene*>{second}, 0.0f);

    const auto* work = lighting.findSceneWork(*second);
    ASSERT_NE(work, nullptr);
    const auto* environment = work->findEnvironmentLightingState(secondEntity);
    EXPECT_NE(environment, nullptr);
    if (environment) {
        EXPECT_EQ(environment->lastDirtyReason, "scene seed");
    }
    // Nothing of the dead Scene answers through this one.
    EXPECT_EQ(work->findEnvironmentLightingState(firstEntity), nullptr);

    second->~Scene();
}

/// Resolving a billboard builds its runtime material, so this channel needs the
/// factory the rest of the renderer gets from startup.
class SceneDerivedStateBindingTest : public ::testing::Test
{
  protected:
    static void SetUpTestSuite()
    {
        reflection::ensureRegistryReady();
        MaterialFactory::init();
        registerBuiltinMaterials();
    }

    static void TearDownTestSuite()
    {
        if (auto* factory = MaterialFactory::get()) {
            factory->destroy();
        }
    }
};

/// Gameplay resource binding keys its queues the same way, so the address-reuse
/// trap applies to the billboard queue too. This channel had no guard at all:
/// the shared set is what makes the fix reach it.
TEST_F(SceneDerivedStateBindingTest, ASceneReusingItsPredecessorsAddressSeedsItsOwnBillboardWork)
{
    alignas(Scene) unsigned char storage[sizeof(Scene)];

    auto* first = ::new (static_cast<void*>(storage)) Scene("first");
    (void)first->getRegistry().create();
    const auto firstEntity = first->getRegistry().create();
    first->getRegistry().emplace<BillboardComponent>(firstEntity);

    GameplayResourceBinding binding;
    binding.prepareScenes(std::vector<Scene*>{first}, 0.0f);
    ASSERT_NE(binding.findSceneWork(*first), nullptr);
    first->~Scene();

    auto* second = ::new (static_cast<void*>(storage)) Scene("second");
    EXPECT_EQ(static_cast<const void*>(first), static_cast<const void*>(second));
    const auto secondEntity = second->getRegistry().create();
    second->getRegistry().emplace<BillboardComponent>(secondEntity);

    binding.prepareScenes(std::vector<Scene*>{second}, 0.0f);

    const auto* work = binding.findSceneWork(*second);
    ASSERT_NE(work, nullptr);
    // The seed queues this Scene's billboard and the same prepare resolves it,
    // which is what leaves the per-entity work behind. A Scene that inherited
    // the dead Scene's work would seed nothing and resolve nothing.
    EXPECT_TRUE(work->entityWork.contains(secondEntity));
    EXPECT_FALSE(work->entityWork.contains(firstEntity));

    second->~Scene();
}

} // namespace
} // namespace ya
