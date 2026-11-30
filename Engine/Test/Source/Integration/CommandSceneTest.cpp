#include "Core/Scripting/ScriptApiRegistry.h"
#include "ECS/Entity.h"
#include "ECS/Systems/Components/PointLightComponent.h"
#include "ECS/Systems/TransformSystem.h"
#include "GameRuntime/Script/CommandScene.h"
#include "Scene/Core/Scene.h"
#include "Scene/Runtime/SceneManager.h"
#include "Scene3D/TransformComponent.h"

#include <gtest/gtest.h>

#include <cmath>
#include <memory>
#include <string>

namespace ya
{

namespace
{

using Json = ScriptApiRegistry::Json;

/// Two scenes the way a play session holds them: the authoring scene, and a
/// clone of it that the main viewport shows while Play runs.
class CommandSceneTest : public ::testing::Test
{
  protected:
    void SetUp() override
    {
        registerCoreScriptApis(ScriptApiRegistry::get());

        _sceneManager = std::make_unique<SceneManager>();
        _authoring    = std::make_shared<Scene>("Authoring");
        _sceneManager->activateScene(_authoring);

        addLight("Lamp", {1.0f, 2.0f, 3.0f});
        addLight("FarLamp", {40.0f, 0.0f, 0.0f});
        _authoring->createNode3D("Empty", _authoring->getRootNode());

        auto& api = ScriptApiRegistry::get();
        api.setActiveSceneProvider([this]() -> Scene* { return _sceneManager->getActiveScene(); });
        api.setSceneSource("test", [this]() {
            std::vector<ScriptApiRegistry::ExposedScene> scenes{{.scene = _authoring.get(), .role = "authoring"}};
            if (_play) {
                scenes.push_back({.scene = _play.get(), .role = "play"});
            }
            return scenes;
        });
    }

    void TearDown() override { ScriptApiRegistry::get().removeSceneSource("test"); }

    void addLight(const std::string& name, const glm::vec3& position)
    {
        Entity* entity    = _authoring->createNode3D(name, _authoring->getRootNode())->getEntity();
        auto*   transform = entity->getComponent<TransformComponent>();
        transform->setPosition(position);
        TransformSystem::computeWorldMatrix(transform);
        entity->addComponent<PointLightComponent>();
    }

    void beginPlay()
    {
        _play = _sceneManager->cloneScene(_authoring.get());
        ASSERT_TRUE(_play);
        _sceneManager->activateScene(_play);
    }

    Json call(const std::string& name, const Json& args = Json::object())
    {
        Json        result;
        std::string error;
        EXPECT_TRUE(ScriptApiRegistry::get().invoke(name, args, result, error)) << name << ": " << error;
        return result;
    }

    std::string callError(const std::string& name, const Json& args)
    {
        Json        result;
        std::string error;
        EXPECT_FALSE(ScriptApiRegistry::get().invoke(name, args, result, error)) << name << " unexpectedly succeeded";
        return error;
    }

    std::unique_ptr<SceneManager> _sceneManager;
    std::shared_ptr<Scene>        _authoring;
    std::shared_ptr<Scene>        _play;
};

} // namespace

TEST_F(CommandSceneTest, ListMergesActiveAndExposedRoles)
{
    const Json scenes = call("scene.list");
    ASSERT_EQ(scenes.size(), 1u) << "the active scene and the exposed authoring scene are one scene";
    EXPECT_EQ(scenes[0]["scene"], _authoring->getInstanceId());
    EXPECT_TRUE(scenes[0]["active"].get<bool>());
    EXPECT_EQ(scenes[0]["roles"], Json::array({"authoring"}));

    beginPlay();
    const Json playing = call("scene.list");
    ASSERT_EQ(playing.size(), 2u);
    for (const Json& row : playing) {
        const bool bPlay = row["scene"] == _play->getInstanceId();
        EXPECT_EQ(row["active"].get<bool>(), bPlay) << "the main viewport shows the play copy";
        EXPECT_EQ(row["roles"], Json::array({bPlay ? "play" : "authoring"}));
    }
}

TEST_F(CommandSceneTest, DefaultIsTheActiveSceneAndSceneArgSelectsAnother)
{
    beginPlay();
    Entity* playLamp = _play->getEntityByName("Lamp");
    ASSERT_NE(playLamp, nullptr);
    auto* playTransform = playLamp->getComponent<TransformComponent>();
    playTransform->setPosition({9.0f, 9.0f, 9.0f});
    TransformSystem::computeWorldMatrix(playTransform);

    const Json byDefault = call("entity.get", {{"name", "Lamp"}});
    EXPECT_EQ(byDefault["worldPosition"], Json::array({9.0, 9.0, 9.0})) << "no scene arg reads what the viewport shows";

    const Json authoring = call("entity.get", {{"name", "Lamp"}, {"scene", _authoring->getInstanceId()}});
    EXPECT_EQ(authoring["worldPosition"], Json::array({1.0, 2.0, 3.0}));
}

TEST_F(CommandSceneTest, UuidAddressesTheSameEntityInEitherScene)
{
    const uint64_t uuid = call("entity.get", {{"name", "Lamp"}})["uuid"].get<uint64_t>();
    ASSERT_NE(uuid, 0u);

    beginPlay();
    const Json inPlay = call("entity.get", {{"uuid", uuid}});
    EXPECT_EQ(inPlay["name"], "Lamp");
    const Json inAuthoring = call("entity.get", {{"uuid", uuid}, {"scene", _authoring->getInstanceId()}});
    EXPECT_EQ(inAuthoring["name"], "Lamp");
    EXPECT_EQ(inPlay["uuid"], inAuthoring["uuid"]);
}

TEST_F(CommandSceneTest, UnknownSceneNamesTheAddressableOnes)
{
    const std::string error = callError("entity.list", {{"scene", 999999}});
    EXPECT_NE(error.find("999999"), std::string::npos) << error;
    EXPECT_NE(error.find(std::to_string(_authoring->getInstanceId())), std::string::npos) << error;
}

TEST_F(CommandSceneTest, QueryFiltersByComponentAndSortsByDistance)
{
    const Json lights = call("entity.query", {{"with", Json::array({"PointLightComponent"})}});
    ASSERT_EQ(lights.size(), 2u);
    for (const Json& light : lights) {
        EXPECT_TRUE(light["components"].contains("PointLightComponent"));
        EXPECT_FALSE(light["components"].contains("TransformComponent")) << "only the listed components are serialized";
    }

    const Json near = call("entity.query",
                           {{"with", Json::array({"PointLightComponent"})},
                            {"near", Json::array({0.0, 0.0, 0.0})},
                            {"radius", 10.0}});
    ASSERT_EQ(near.size(), 1u);
    EXPECT_EQ(near[0]["name"], "Lamp");
    EXPECT_NEAR(near[0]["distance"].get<float>(), std::sqrt(14.0f), 1e-4f);

    const Json sorted = call("entity.query", {{"with", Json::array({"PointLightComponent"})}, {"near", Json::array({40.0, 0.0, 0.0})}});
    ASSERT_EQ(sorted.size(), 2u);
    EXPECT_EQ(sorted[0]["name"], "FarLamp") << "nearest first";
}

TEST_F(CommandSceneTest, QueryRejectsUnknownComponentByName)
{
    const std::string error = callError("entity.query", {{"with", Json::array({"NoSuchComponent"})}});
    EXPECT_NE(error.find("NoSuchComponent"), std::string::npos) << error;
}

} // namespace ya
