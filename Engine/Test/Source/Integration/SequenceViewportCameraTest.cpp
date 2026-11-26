#include "GameEditor/EditorLayer.h"
#include "GameEditor/EditorViewProducer.h"
#include "GameEditor/Sequence/EditorSequencePlayer.h"

#include "Core/System/VirtualFileSystem.h"
#include "ECS/Component.h"
#include "ECS/Entity.h"
#include "ECS/Systems/Components/CameraComponent.h"
#include "ECS/Systems/Components/DirectionalLightComponent.h"
#include "GameRuntime/App.h"
#include "Render3D/Common/SceneViewProducer.h"
#include "Scene/Core/Scene.h"
#include "Scene3D/TransformComponent.h"

#include <gtest/gtest.h>

#include <glm/glm.hpp>
#include <glm/gtc/epsilon.hpp>

#include <filesystem>
#include <fstream>
#include <string>

namespace ya
{
namespace
{

/// The authoring viewport's declared camera, as the producer handed it to the
/// renderer. Everything here is read from that declaration, because that is the
/// only thing the picture depends on.
/// entt::null as the integer a handle comparison sees; spelled out so this test
/// does not have to name an entt type.
constexpr uint32_t kNullOwner = 0xFFFFFFFFu;

struct FAuthoringView
{
    bool      bDeclared = false;
    glm::mat4 view{1.0f};
    glm::mat4 projection{1.0f};
    glm::vec3 cameraPos{0.0f};
    /// Raw handle: the declaration's owner, or entt's null value when no
    /// entity owns the View (the authoring camera is not a scene entity).
    uint32_t  viewOwner = kNullOwner;
};

SceneViewCollectContext makeContext(Scene& scene)
{
    return SceneViewCollectContext{
        .activeScene      = &scene,
        .renderResolution = {.width = 1280u, .height = 720u},
        .hostTick         = 1,
        .deltaTime        = 1.0f / 60.0f,
    };
}

FAuthoringView readAuthoringView(EditorViewProducer& producer, Scene& scene)
{
    SceneViewCollector collector;
    producer.collectSceneViews(makeContext(scene), collector);
    for (const SceneViewDesc& view : collector.views()) {
        if (view.viewId == producer.authoringKey().viewId()) {
            return FAuthoringView{
                .bDeclared = true,
                .view      = view.view,
                .projection = view.projection,
                .cameraPos = view.cameraPos,
                .viewOwner = static_cast<uint32_t>(view.viewOwner),
            };
        }
    }
    return {};
}

bool near(glm::vec3 a, glm::vec3 b)
{
    return glm::all(glm::epsilonEqual(a, b, 1e-4f));
}

/// A sequence document on disk plus the scene it binds to. Written through
/// std::ofstream because this is a test, not application code.
class SequenceViewportCameraTest : public ::testing::Test
{
  protected:
    std::filesystem::path _dir;

    void SetUp() override
    {
        const ::testing::TestInfo* info = ::testing::UnitTest::GetInstance()->current_test_info();
        _dir = std::filesystem::temp_directory_path() /
               ("ya-sequence-viewport-" + std::to_string(info->line()) + "-" +
                std::to_string(::testing::UnitTest::GetInstance()->random_seed()));
        std::filesystem::remove_all(_dir);
        std::filesystem::create_directories(_dir);
        // loadSequence reads through the VFS, and these cases are the only
        // thing running under their filter, so the process-wide instance has to
        // exist here rather than being inherited from another suite.
        if (VirtualFileSystem::get() == nullptr) {
            VirtualFileSystem::init();
        }
    }

    void TearDown() override { std::filesystem::remove_all(_dir); }

    std::string writeDocument(std::string_view content)
    {
        const std::filesystem::path path = _dir / "camera.sequence.json";
        std::ofstream stream(path);
        EXPECT_TRUE(stream.is_open());
        stream << content;
        stream.close();
        return path.string();
    }
};

/// A scene whose Camera entity (id 1000) is at the origin looking down -Z, so
/// its view matrix is the identity and any other camera is trivially different.
Entity* makeCameraEntity(Scene& scene)
{
    Node3D* node = scene.createNode3D("Camera");
    EXPECT_NE(node, nullptr);
    Entity* entity = node->getEntity();
    entity->getComponent<IDComponent>()->_id = UUID(1000);
    entity->addComponent<CameraComponent>();
    auto* transform = entity->getComponent<TransformComponent>();
    transform->setPosition({0.0f, 0.0f, 0.0f});
    transform->setRotation({0.0f, 0.0f, 0.0f});
    return entity;
}

constexpr const char* kCameraDocument = R"({
 "duration": 30,
 "loop": false,
 "tracks": [
  {"entityId": 1000, "entity": "Camera", "component": "TransformComponent", "property": "_position",
   "keys": [{"frame": 0, "value": [0.0, 0.0, 0.0]}, {"frame": 30, "value": [10.0, 0.0, 0.0]}]}
 ]
})";

} // namespace

// Playback moves the authoring viewport onto the sequence's camera, and Stop
// puts the editor camera back with nothing to clean up.
TEST_F(SequenceViewportCameraTest, PlaybackMovesTheAuthoringViewportAndStopRestoresIt)
{
    App             app;
    EditorLayer     layer(&app);
    EditorViewProducer producer;
    producer.bind(app, layer);
    layer.addViewportShown();
    layer.notifyViewportWidgetRect(Rect2D{.pos = {0.0f, 0.0f}, .extent = {960.0f, 540.0f}}, {});

    Scene scene("SequenceViewport");
    Entity* camera = makeCameraEntity(scene);
    ASSERT_NE(camera, nullptr);

    layer.getCamera().setPosition({0.0f, 0.0f, 100.0f});
    layer.getCamera().setRotation({0.0f, 0.0f, 0.0f});

    const std::string path = writeDocument(kCameraDocument);
    EditorSequencePlayer player([&scene]() -> Scene* { return &scene; });
    ASSERT_TRUE(player.load(path, &scene)) << player.error();

    const uint64_t providerId = 42;
    layer.setSequenceCameraProvider(providerId,
                                    [&player](Scene& target) { return player.boundCameraEntity(target); });

    const FAuthoringView before = readAuthoringView(producer, scene);
    ASSERT_TRUE(before.bDeclared);
    EXPECT_TRUE(near(before.cameraPos, {0.0f, 0.0f, 100.0f}));
    EXPECT_EQ(before.viewOwner, kNullOwner);

    player.play();
    const FAuthoringView during = readAuthoringView(producer, scene);
    ASSERT_TRUE(during.bDeclared);
    EXPECT_TRUE(near(during.cameraPos, {0.0f, 0.0f, 0.0f})) << "viewport should be the sequence camera";
    EXPECT_EQ(during.viewOwner, static_cast<uint32_t>(camera->getHandle()));

    // Advancing the document moves the viewport, which is the point of the
    // whole exercise: the picture follows the recording.
    ASSERT_EQ(player.setFrame(15), 1u);
    const FAuthoringView moved = readAuthoringView(producer, scene);
    EXPECT_TRUE(near(moved.cameraPos, {5.0f, 0.0f, 0.0f}));

    // The FreeCamera was never touched, so restoring is the absence of a
    // provider answer rather than an undo step.
    EXPECT_TRUE(near(layer.getCamera().getPosition(), {0.0f, 0.0f, 100.0f}));

    player.stop();
    const FAuthoringView after = readAuthoringView(producer, scene);
    ASSERT_TRUE(after.bDeclared);
    EXPECT_TRUE(near(after.cameraPos, {0.0f, 0.0f, 100.0f}));
    EXPECT_EQ(after.viewOwner, kNullOwner);
    EXPECT_TRUE(near(layer.getCamera().getPosition(), {0.0f, 0.0f, 100.0f}));
}

// Pause keeps the pose on screen, so the viewport keeps that camera: the user
// is looking at the frame they paused on, not at the editor camera.
TEST_F(SequenceViewportCameraTest, PausingKeepsThePosedCameraOnScreen)
{
    App             app;
    EditorLayer     layer(&app);
    EditorViewProducer producer;
    producer.bind(app, layer);
    layer.addViewportShown();

    Scene scene("SequenceViewport");
    ASSERT_NE(makeCameraEntity(scene), nullptr);
    layer.getCamera().setPosition({0.0f, 0.0f, 100.0f});

    const std::string path = writeDocument(kCameraDocument);
    EditorSequencePlayer player([&scene]() -> Scene* { return &scene; });
    ASSERT_TRUE(player.load(path, &scene)) << player.error();
    layer.setSequenceCameraProvider(11, [&player](Scene& target) { return player.boundCameraEntity(target); });

    player.play();
    ASSERT_EQ(player.setFrame(30), 1u);
    EXPECT_TRUE(near(readAuthoringView(producer, scene).cameraPos, {10.0f, 0.0f, 0.0f}));

    player.pause();
    EXPECT_FALSE(player.isPlaying());
    EXPECT_TRUE(near(readAuthoringView(producer, scene).cameraPos, {10.0f, 0.0f, 0.0f}));

    player.stop();
    EXPECT_TRUE(near(readAuthoringView(producer, scene).cameraPos, {0.0f, 0.0f, 100.0f}));
}

// The switch is immediate in both directions: it gates the same per-frame
// query, so no re-registration or reload is involved.
TEST_F(SequenceViewportCameraTest, TheFollowSwitchTakesEffectImmediately)
{
    App             app;
    EditorLayer     layer(&app);
    EditorViewProducer producer;
    producer.bind(app, layer);
    layer.addViewportShown();

    Scene scene("SequenceViewport");
    ASSERT_NE(makeCameraEntity(scene), nullptr);
    layer.getCamera().setPosition({0.0f, 0.0f, 100.0f});

    const std::string path = writeDocument(kCameraDocument);
    EditorSequencePlayer player([&scene]() -> Scene* { return &scene; });
    ASSERT_TRUE(player.load(path, &scene)) << player.error();
    layer.setSequenceCameraProvider(7, [&player](Scene& target) { return player.boundCameraEntity(target); });

    player.play();
    EXPECT_TRUE(near(readAuthoringView(producer, scene).cameraPos, {0.0f, 0.0f, 0.0f}));

    player.setFollowViewport(false);
    EXPECT_TRUE(near(readAuthoringView(producer, scene).cameraPos, {0.0f, 0.0f, 100.0f}));

    player.setFollowViewport(true);
    EXPECT_TRUE(near(readAuthoringView(producer, scene).cameraPos, {0.0f, 0.0f, 0.0f}));
}

// A document that drives no camera entity leaves the viewport alone, even
// while it plays.
TEST_F(SequenceViewportCameraTest, ADocumentWithoutACameraTrackLeavesTheViewportAlone)
{
    App             app;
    EditorLayer     layer(&app);
    EditorViewProducer producer;
    producer.bind(app, layer);
    layer.addViewportShown();

    Scene scene("SequenceViewport");
    Node3D* light = scene.createNode3D("Light");
    ASSERT_NE(light, nullptr);
    ASSERT_NE(light->getEntity()->addComponent<DirectionalLightComponent>(), nullptr);
    layer.getCamera().setPosition({0.0f, 0.0f, 100.0f});

    // The document names the light by the id this scene gives it: a sequence
    // that animates something other than a camera must not move the viewport.
    light->getEntity()->getComponent<IDComponent>()->_id = UUID(1000);
    const std::string path = writeDocument(R"({
 "duration": 10,
 "tracks": [
  {"entityId": 1000, "entity": "Light", "component": "DirectionalLightComponent", "property": "intensity",
   "keys": [{"frame": 0, "value": [1.0]}, {"frame": 10, "value": [2.0]}]}
 ]
})");
    EditorSequencePlayer player([&scene]() -> Scene* { return &scene; });
    ASSERT_TRUE(player.load(path, &scene)) << player.error();
    layer.setSequenceCameraProvider(9, [&player](Scene& target) { return player.boundCameraEntity(target); });

    player.play();
    EXPECT_TRUE(near(readAuthoringView(producer, scene).cameraPos, {0.0f, 0.0f, 100.0f}));
}

} // namespace ya
