#include "GameEditor/Sequence/EditorSequencePlayer.h"

#include "ECS/Entity.h"
#include "Scene/Core/Scene.h"
#include "Scene3D/TransformComponent.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>

namespace ya
{
namespace
{

/// Every case reads a real document: load() is where the optional frameRate
/// and the frame validation live, so faking the parse would test nothing.
class EditorSequencePlayerTest : public ::testing::Test
{
  protected:
    std::filesystem::path _dir;

    void SetUp() override
    {
        const ::testing::TestInfo* info = ::testing::UnitTest::GetInstance()->current_test_info();
        _dir = std::filesystem::temp_directory_path() /
               ("ya-sequence-player-test-" + std::to_string(info->line()) + "-" +
                std::to_string(::testing::UnitTest::GetInstance()->random_seed()));
        std::filesystem::remove_all(_dir);
        std::filesystem::create_directories(_dir);
    }

    void TearDown() override { std::filesystem::remove_all(_dir); }

    std::string writeDocument(std::string_view content)
    {
        const std::filesystem::path path = _dir / "probe.sequence.json";
        std::ofstream stream(path);
        EXPECT_TRUE(stream.is_open());
        stream << content;
        stream.close();
        return path.string();
    }
};

/// One track, duration 30: position.z runs 0 -> 30 over the document.
constexpr const char* kThirtyFrameDocument = R"({
 "duration": 30,
 "loop": false,
 "tracks": [
  {"entity": "Camera", "component": "TransformComponent", "property": "_position",
   "keys": [{"frame": 0, "value": [0.0, 0.0, 0.0]}, {"frame": 30, "value": [0.0, 0.0, 30.0]}]}
 ]
})";

constexpr const char* kLoopingTenFrameDocument = R"({
 "duration": 10,
 "loop": true,
 "frameRate": 30,
 "tracks": [
  {"entity": "Camera", "component": "TransformComponent", "property": "_position",
   "keys": [{"frame": 0, "value": [0.0, 0.0, 0.0]}, {"frame": 10, "value": [0.0, 0.0, 10.0]}]}
 ]
})";

constexpr const char* kOneShotTenFrameDocument = R"({
 "duration": 10,
 "loop": false,
 "frameRate": 30,
 "tracks": [
  {"entity": "Camera", "component": "TransformComponent", "property": "_position",
   "keys": [{"frame": 0, "value": [0.0, 0.0, 0.0]}, {"frame": 10, "value": [0.0, 0.0, 10.0]}]}
 ]
})";

TEST_F(EditorSequencePlayerTest, OldDocumentWithoutFrameRatePlaysAtThirty)
{
    EditorSequencePlayer player;
    ASSERT_TRUE(player.load(writeDocument(kThirtyFrameDocument)));
    EXPECT_FLOAT_EQ(player.frameRate(), 30.0f);
    EXPECT_EQ(player.frameCount(), 30u);
}

TEST_F(EditorSequencePlayerTest, DocumentFrameRateIsUsed)
{
    EditorSequencePlayer player;
    ASSERT_TRUE(player.load(writeDocument(R"({
 "duration": 24,
 "frameRate": 24,
 "tracks": [
  {"entity": "Camera", "component": "TransformComponent", "property": "_position",
   "keys": [{"frame": 0, "value": [0.0, 0.0, 0.0]}, {"frame": 24, "value": [0.0, 0.0, 24.0]}]}
 ]
})")));
    EXPECT_FLOAT_EQ(player.frameRate(), 24.0f);
    EXPECT_EQ(player.frameCount(), 24u);
}

TEST_F(EditorSequencePlayerTest, ZeroFrameRateIsRefusedAndKeepsTheLoadedDocument)
{
    EditorSequencePlayer player;
    ASSERT_TRUE(player.load(writeDocument(kThirtyFrameDocument)));
    EXPECT_FALSE(player.load(writeDocument(R"({
 "duration": 30,
 "frameRate": 0,
 "tracks": [
  {"entity": "Camera", "component": "TransformComponent", "property": "_position",
   "keys": [{"frame": 0, "value": [0.0, 0.0, 0.0]}]}
 ]
})")));
    EXPECT_FALSE(player.error().empty());
    EXPECT_TRUE(player.isLoaded());
    EXPECT_FLOAT_EQ(player.frameRate(), 30.0f);
}

TEST_F(EditorSequencePlayerTest, AdvanceMovesByDeltaTimesFrameRate)
{
    EditorSequencePlayer player;
    ASSERT_TRUE(player.load(writeDocument(kThirtyFrameDocument)));
    player.play();
    (void)player.advance(0.1);
    EXPECT_EQ(player.currentFrame(), 3u);
    (void)player.advance(0.1);
    EXPECT_EQ(player.currentFrame(), 6u);
    (void)player.advance(0.1);
    EXPECT_EQ(player.currentFrame(), 9u);
}

TEST_F(EditorSequencePlayerTest, AFractionOfAFrameCarriesToTheNextTick)
{
    EditorSequencePlayer player;
    ASSERT_TRUE(player.load(writeDocument(kThirtyFrameDocument)));
    player.play();
    (void)player.advance(0.05); // 1.5 frames
    EXPECT_EQ(player.currentFrame(), 1u);
    (void)player.advance(0.05); // 1.5 + 0.5 carried = 2 frames
    EXPECT_EQ(player.currentFrame(), 3u);
}

TEST_F(EditorSequencePlayerTest, LoopWrapsAtTheEndAndKeepsPlaying)
{
    EditorSequencePlayer player;
    ASSERT_TRUE(player.load(writeDocument(kLoopingTenFrameDocument)));
    ASSERT_EQ(player.setFrame(9), 0u); // no scene resolver: pose only
    player.play();
    (void)player.advance(0.1); // 3 frames past the end
    EXPECT_EQ(player.currentFrame(), 2u);
    EXPECT_TRUE(player.isPlaying());
}

TEST_F(EditorSequencePlayerTest, OneShotStopsOnTheLastFrame)
{
    EditorSequencePlayer player;
    ASSERT_TRUE(player.load(writeDocument(kOneShotTenFrameDocument)));
    (void)player.setFrame(9);
    player.play();
    (void)player.advance(0.1); // 3 frames, only 1 left
    EXPECT_EQ(player.currentFrame(), 10u);
    EXPECT_FALSE(player.isPlaying());
}

TEST_F(EditorSequencePlayerTest, StopRewindsAndPauses)
{
    EditorSequencePlayer player;
    ASSERT_TRUE(player.load(writeDocument(kThirtyFrameDocument)));
    (void)player.setFrame(7);
    player.play();
    (void)player.stop();
    EXPECT_EQ(player.currentFrame(), 0u);
    EXPECT_FALSE(player.isPlaying());
}

TEST_F(EditorSequencePlayerTest, SetLoopChangesTheWrappingPolicy)
{
    EditorSequencePlayer player;
    ASSERT_TRUE(player.load(writeDocument(kOneShotTenFrameDocument)));
    (void)player.setFrame(9);
    player.setLoop(true);
    player.play();
    (void)player.advance(0.1);
    EXPECT_EQ(player.currentFrame(), 2u);
    EXPECT_TRUE(player.isPlaying());
}

TEST_F(EditorSequencePlayerTest, AppliedFrameIsSampledByApplySequence)
{
    Scene scene("SequencePlayback");
    Node* camera = scene.createNode3D("Camera");
    ASSERT_NE(camera, nullptr);
    ASSERT_NE(camera->getEntity(), nullptr);
    auto* transform = camera->getEntity()->getComponent<TransformComponent>();
    ASSERT_NE(transform, nullptr);

    EditorSequencePlayer player([&scene]() -> Scene* { return &scene; });
    ASSERT_TRUE(player.load(writeDocument(kThirtyFrameDocument)));
    EXPECT_EQ(player.setFrame(15), 1u); // one track applied
    EXPECT_FLOAT_EQ(transform->getPosition().z, 15.0f);
}

TEST_F(EditorSequencePlayerTest, NoSceneResolverWritesNothing)
{
    Scene scene("SequenceNoWrite");
    Node* camera = scene.createNode3D("Camera");
    ASSERT_NE(camera, nullptr);
    auto* transform = camera->getEntity()->getComponent<TransformComponent>();
    ASSERT_NE(transform, nullptr);
    transform->setPosition({0.0f, 0.0f, 1.0f});

    // The resolver's null result is the "do not touch the authoring scene"
    // contract the tab's Preview switch relies on.
    EditorSequencePlayer player([]() -> Scene* { return nullptr; });
    ASSERT_TRUE(player.load(writeDocument(kThirtyFrameDocument)));
    EXPECT_EQ(player.setFrame(15), 0u);
    EXPECT_FLOAT_EQ(transform->getPosition().z, 1.0f);
}

} // namespace
} // namespace ya
