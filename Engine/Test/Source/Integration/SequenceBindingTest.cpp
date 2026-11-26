#include "GameEditor/Sequence/EditorSequencePlayer.h"
#include "GameRuntime/Sequence/Sequence.h"
#include "GameRuntime/Sequence/SequenceBinding.h"

#include "Core/System/VirtualFileSystem.h"
#include "Core/UUID.h"
#include "ECS/Component.h"
#include "ECS/Entity.h"
#include "ECS/Systems/Components/CameraComponent.h"
#include "Scene/Core/Scene.h"
#include "ECS/Systems/Components/DirectionalLightComponent.h"
#include "Scene/Serialization/SceneSerializer.h"
#include "Scene3D/TransformComponent.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ya
{
namespace
{

using KeyList = std::vector<std::pair<uint64_t, std::vector<float>>>;

/// A scene with one Camera entity (a TransformComponent and, when asked, a
/// CameraComponent) whose document id the test controls, so id binding is
/// exercised against the same uuid the .scene.json would persist.
struct FSceneWithCamera
{
    Scene              scene{"SequenceBinding"};
    Entity*            camera    = nullptr;
    TransformComponent* transform = nullptr;

    explicit FSceneWithCamera(uint64_t id = 1000, const char* name = "Camera")
    {
        Node* node = scene.createNode3D(name);
        camera     = node->getEntity();
        camera->getComponent<IDComponent>()->_id = UUID(id);
        transform  = camera->getComponent<TransformComponent>();
    }
};

FSequenceTrack makeTrack(std::optional<uint64_t> entityId,
                         std::string           entity,
                         std::string           component,
                         std::string           property,
                         const KeyList&        keys)
{
    FSequenceTrack track;
    track.entityId  = entityId;
    track.entity    = std::move(entity);
    track.component = std::move(component);
    track.property  = std::move(property);
    for (const auto& [frame, channels] : keys) {
        FSequenceKey key;
        key.frame = frame;
        key.value.channels = channels;
        track.keys.push_back(std::move(key));
    }
    return track;
}

FSequence makeDocument(bool loop, uint64_t duration, std::vector<FSequenceTrack> tracks)
{
    FSequence document;
    document.bLoop    = loop;
    document.duration = duration;
    document.tracks   = std::move(tracks);
    return document;
}

/// A camera moving 20/80 -> 20/77.6 over 120 frames, the shape csm_slow has.
FSequence slowCameraDocument(std::optional<uint64_t> entityId = 1000, std::string entity = "Camera")
{
    return makeDocument(false, 120,
                        {makeTrack(entityId, entity, "TransformComponent", "_position",
                                   {{0, {0.0f, 20.0f, 80.0f}}, {120, {0.0f, 20.0f, 77.6f}}}),
                         makeTrack(entityId, entity, "TransformComponent", "_rotation",
                                   {{0, {-38.0f, 0.0f, 0.0f}}})});
}

class SequenceBindingTest : public ::testing::Test
{
  protected:
    std::filesystem::path _dir;

    void SetUp() override
    {
        const ::testing::TestInfo* info = ::testing::UnitTest::GetInstance()->current_test_info();
        _dir = std::filesystem::temp_directory_path() /
               ("ya-sequence-binding-test-" + std::to_string(info->line()) + "-" +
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

    std::string writeDocument(std::string_view content, std::string_view name = "probe.sequence.json")
    {
        const std::filesystem::path path = _dir / name;
        std::ofstream stream(path);
        EXPECT_TRUE(stream.is_open());
        stream << content;
        stream.close();
        return path.string();
    }
};

// ① An id binding keeps working when the entity is renamed.
TEST_F(SequenceBindingTest, EntityIdBindingSurvivesRename)
{
    FSceneWithCamera world(1000, "Camera");
    const FSequence  document = slowCameraDocument();

    FCompiledSequence compiled;
    std::string       error;
    ASSERT_TRUE(compileSequence(document, world.scene, compiled, error)) << error;
    ASSERT_EQ(compiled.bindings.size(), 2u);
    EXPECT_TRUE(compiled.bindings[0].bById);
    EXPECT_FALSE(compiled.bindings[0].bNameFallback);

    FSequenceApplyResult applied = applyCompiledSequence(world.scene, compiled, 60);
    ASSERT_TRUE(applied.error.empty()) << applied.error;
    EXPECT_EQ(applied.applied, 2u);
    EXPECT_FLOAT_EQ(world.transform->getPosition().x, 0.0f);
    EXPECT_FLOAT_EQ(world.transform->getPosition().y, 20.0f);
    EXPECT_FLOAT_EQ(world.transform->getPosition().z, 78.8f);
    // The reflected write may not go through setPosition, so the notify step
    // is what marks the transform dirty; assert it actually happened.
    EXPECT_TRUE(world.transform->isLocalDirty());

    world.camera->name = "CameraRenamed";
    applied = applyCompiledSequence(world.scene, compiled, 120);
    ASSERT_TRUE(applied.error.empty()) << applied.error;
    EXPECT_EQ(applied.applied, 2u);
    EXPECT_FLOAT_EQ(world.transform->getPosition().z, 77.6f);
    EXPECT_FLOAT_EQ(world.transform->getRotation().x, -38.0f);
}

// ② A legacy name-bound document binds, warns in its notes, and applies.
TEST_F(SequenceBindingTest, NameBindingWarnsAndStillApplies)
{
    FSceneWithCamera world(1000, "Camera");
    const FSequence  document = slowCameraDocument(std::nullopt, "Camera");

    FCompiledSequence compiled;
    std::string       error;
    ASSERT_TRUE(compileSequence(document, world.scene, compiled, error)) << error;
    ASSERT_EQ(compiled.bindings.size(), 2u);
    EXPECT_TRUE(compiled.bindings[0].bNameFallback);
    EXPECT_FALSE(compiled.bindings[0].bById);
    // Notes also carry the "document declares no scene" remark, so look for the
    // name-binding one instead of assuming it is first.
    bool sawNameWarning = false;
    for (const std::string& note : compiled.notes) {
        sawNameWarning = sawNameWarning || note.find("entityId") != std::string::npos;
    }
    EXPECT_TRUE(sawNameWarning) << (compiled.notes.empty() ? "no notes" : compiled.notes.front());

    const FSequenceApplyResult applied = applyCompiledSequence(world.scene, compiled, 60);
    ASSERT_TRUE(applied.error.empty()) << applied.error;
    EXPECT_FLOAT_EQ(world.transform->getPosition().z, 78.8f);

    // Binding resolved the entity once, so a later rename does not break this
    // playback: the name was only how the target was found. A *new* bind after
    // the rename does fail, which is what the note warned about.
    world.camera->name = "CameraRenamed";
    const FSequenceApplyResult afterRename = applyCompiledSequence(world.scene, compiled, 120);
    ASSERT_TRUE(afterRename.error.empty()) << afterRename.error;
    EXPECT_FLOAT_EQ(world.transform->getPosition().z, 77.6f);

    FCompiledSequence rebind;
    std::string       rebindError;
    EXPECT_FALSE(compileSequence(document, world.scene, rebind, rebindError));
    EXPECT_NE(rebindError.find("no entity named 'Camera'"), std::string::npos) << rebindError;
    EXPECT_NE(rebindError.find("track 0"), std::string::npos) << rebindError;
}

// ③ Unknown entity / component / field are load-time errors with readable text.
TEST_F(SequenceBindingTest, UnknownTargetsFailCompileWithReadableErrors)
{
    FSceneWithCamera world(1000, "Camera");
    FCompiledSequence compiled;
    std::string       error;

    // Unknown entity id.
    FSequence document = slowCameraDocument(4242, "Camera");
    EXPECT_FALSE(compileSequence(document, world.scene, compiled, error));
    EXPECT_NE(error.find("track 0"), std::string::npos) << error;
    EXPECT_NE(error.find("no entity with id 4242"), std::string::npos) << error;
    EXPECT_FALSE(compiled.isCompiled()); // untouched on failure

    // Unknown component name.
    document = makeDocument(false, 10,
                            {makeTrack(1000, "Camera", "BogusComponent", "_position", {{0, {0.0f, 0.0f, 0.0f}}})});
    EXPECT_FALSE(compileSequence(document, world.scene, compiled, error));
    EXPECT_NE(error.find("BogusComponent"), std::string::npos) << error;
    EXPECT_NE(error.find("not registered"), std::string::npos) << error;

    // Unknown field on a real component.
    document = makeDocument(false, 10,
                            {makeTrack(1000, "Camera", "TransformComponent", "_noSuchField",
                                       {{0, {0.0f, 0.0f, 0.0f}}})});
    EXPECT_FALSE(compileSequence(document, world.scene, compiled, error));
    EXPECT_NE(error.find("no reflected field '_noSuchField'"), std::string::npos) << error;
    EXPECT_NE(error.find("TransformComponent"), std::string::npos) << error;
    EXPECT_NE(error.find("'Camera' (id 1000)"), std::string::npos) << error;
}

// The error text itself, printed, so the shape of a load-time failure is
// inspectable without a debugger: track index, entity label + id, component,
// field, and the reason.
TEST_F(SequenceBindingTest, CompileErrorTextIsReadable)
{
    FSceneWithCamera world(1000, "Camera");
    const FSequence  document =
        makeDocument(false, 10,
                     {makeTrack(1000, "Camera", "TransformComponent", "_postion", // deliberate typo
                                {{0, {0.0f, 20.0f, 80.0f}}})});

    FCompiledSequence compiled;
    std::string       error;
    EXPECT_FALSE(compileSequence(document, world.scene, compiled, error));
    std::cout << "[sequence compile error] " << error << std::endl;
    EXPECT_NE(error.find("track 0"), std::string::npos) << error;
    EXPECT_NE(error.find("'Camera' (id 1000)"), std::string::npos) << error;
    EXPECT_NE(error.find("TransformComponent"), std::string::npos) << error;
    EXPECT_NE(error.find("_postion"), std::string::npos) << error;
    EXPECT_NE(error.find("no reflected field"), std::string::npos) << error;
}

// ④ A value whose channel count does not match the field is a compile error.
TEST_F(SequenceBindingTest, ChannelCountMismatchFailsCompile)
{
    FSceneWithCamera world(1000, "Camera");
    const FSequence  document = makeDocument(
        false, 10,
        {makeTrack(1000, "Camera", "TransformComponent", "_position", {{0, {0.0f, 0.0f}}})});

    FCompiledSequence compiled;
    std::string       error;
    EXPECT_FALSE(compileSequence(document, world.scene, compiled, error));
    EXPECT_NE(error.find("expects 3 channel(s)"), std::string::npos) << error;
    EXPECT_NE(error.find("has 2"), std::string::npos) << error;
}

// ⑤ Loop and one-shot keep the sampled time they always had.
TEST_F(SequenceBindingTest, LoopAndOneShotSamplingIsUnchanged)
{
    FSceneWithCamera world(1000, "Camera");
    const FSequence  looping =
        makeDocument(true, 20,
                     {makeTrack(1000, "Camera", "TransformComponent", "_position",
                                {{0, {0.0f, 0.0f, 0.0f}}, {20, {0.0f, 0.0f, 20.0f}}})});

    FCompiledSequence compiled;
    std::string       error;
    ASSERT_TRUE(compileSequence(looping, world.scene, compiled, error)) << error;
    ASSERT_TRUE(applyCompiledSequence(world.scene, compiled, 25).error.empty());
    EXPECT_FLOAT_EQ(world.transform->getPosition().z, 5.0f); // 25 % 20 = 5
    ASSERT_TRUE(applyCompiledSequence(world.scene, compiled, 45).error.empty());
    EXPECT_FLOAT_EQ(world.transform->getPosition().z, 5.0f);

    FSceneWithCamera other(1000, "Camera");
    const FSequence  oneShot =
        makeDocument(false, 20,
                     {makeTrack(1000, "Camera", "TransformComponent", "_position",
                                {{0, {0.0f, 0.0f, 0.0f}}, {20, {0.0f, 0.0f, 20.0f}}})});
    FCompiledSequence oneShotCompiled;
    ASSERT_TRUE(compileSequence(oneShot, other.scene, oneShotCompiled, error)) << error;
    ASSERT_TRUE(applyCompiledSequence(other.scene, oneShotCompiled, 25).error.empty());
    EXPECT_FLOAT_EQ(other.transform->getPosition().z, 20.0f); // clamped to the last key
    ASSERT_TRUE(applyCompiledSequence(other.scene, oneShotCompiled, 0).error.empty());
    EXPECT_FLOAT_EQ(other.transform->getPosition().z, 0.0f);
}

// ⑥ Compiled apply matches the legacy entry point and the documented csm_slow
// poses at three frame numbers.
TEST_F(SequenceBindingTest, CompiledApplyMatchesLegacyOnCsmSlowFrames)
{
    const FSequence document = slowCameraDocument();
    const uint64_t  frames[] = {0, 35, 120};

    FSceneWithCamera compiledScene(1000, "Camera");
    FCompiledSequence compiled;
    std::string       error;
    ASSERT_TRUE(compileSequence(document, compiledScene.scene, compiled, error)) << error;

    std::vector<float> compiledZ;
    std::vector<float> compiledRotX;
    for (uint64_t frame : frames) {
        const FSequenceApplyResult applied = applyCompiledSequence(compiledScene.scene, compiled, frame);
        ASSERT_TRUE(applied.error.empty()) << applied.error;
        EXPECT_EQ(applied.applied, 2u);
        compiledZ.push_back(compiledScene.transform->getPosition().z);
        compiledRotX.push_back(compiledScene.transform->getRotation().x);
    }

    // The values the pre-reflection implementation produced for these frames.
    EXPECT_FLOAT_EQ(compiledZ[0], 80.0f);
    EXPECT_FLOAT_EQ(compiledZ[1], 79.3f);
    EXPECT_FLOAT_EQ(compiledZ[2], 77.6f);
    for (float rotation : compiledRotX) {
        EXPECT_FLOAT_EQ(rotation, -38.0f);
    }

    // The legacy wrapper (still used by the recording path) agrees frame for
    // frame on an independent scene.
    FSceneWithCamera legacyScene(1000, "Camera");
    for (std::size_t i = 0; i < std::size(frames); ++i) {
        EXPECT_EQ(applySequence(legacyScene.scene, document, frames[i]), 2u);
        EXPECT_FLOAT_EQ(legacyScene.transform->getPosition().z, compiledZ[i]);
        EXPECT_FLOAT_EQ(legacyScene.transform->getRotation().x, compiledRotX[i]);
    }
}

// The viewport query: only while playing, only with the follow switch on, and
// null the moment playback stops (no state to restore).
TEST_F(SequenceBindingTest, BoundCameraEntityFollowsPlaybackAndSwitch)
{
    FSceneWithCamera world(1000, "Camera");
    world.camera->addComponent<CameraComponent>();

    const std::string path = writeDocument(R"({
 "duration": 30,
 "loop": false,
 "tracks": [
  {"entityId": 1000, "entity": "Camera", "component": "TransformComponent", "property": "_position",
   "keys": [{"frame": 0, "value": [0.0, 20.0, 80.0]}, {"frame": 30, "value": [0.0, 20.0, 77.6]}]}
 ]
})");

    EditorSequencePlayer player([&world]() -> Scene* { return &world.scene; });
    ASSERT_TRUE(player.load(path, &world.scene));
    EXPECT_TRUE(player.isBound());

    // Not playing yet: the viewport must keep the FreeCamera.
    EXPECT_EQ(player.boundCameraEntity(world.scene), nullptr);

    player.play();
    EXPECT_EQ(player.boundCameraEntity(world.scene), world.camera);

    player.setFollowViewport(false);
    EXPECT_EQ(player.boundCameraEntity(world.scene), nullptr);

    player.setFollowViewport(true);
    EXPECT_EQ(player.boundCameraEntity(world.scene), world.camera);

    player.stop();
    EXPECT_FALSE(player.isPlaying());
    EXPECT_EQ(player.boundCameraEntity(world.scene), nullptr);
}

// Opening a document whose target is missing fails at load, with the reason on
// the panel, rather than failing on the first played frame.
TEST_F(SequenceBindingTest, LoadAgainstASceneFailsOnUnknownTarget)
{
    FSceneWithCamera world(1000, "Camera");
    const std::string path = writeDocument(R"({
 "duration": 10,
 "tracks": [
  {"entityId": 4242, "entity": "Camera", "component": "TransformComponent", "property": "_position",
   "keys": [{"frame": 0, "value": [0.0, 0.0, 0.0]}]}
 ]
})");

    EditorSequencePlayer player([&world]() -> Scene* { return &world.scene; });
    EXPECT_FALSE(player.load(path, &world.scene));
    EXPECT_FALSE(player.error().empty());
    EXPECT_NE(player.error().find("track 0"), std::string::npos) << player.error();
    EXPECT_NE(player.error().find("4242"), std::string::npos) << player.error();
}

// The document format additions: entityId is preferred, entity stays a label,
// and the top-level scene field is accepted (advisory only).
TEST_F(SequenceBindingTest, DocumentParsesEntityIdAndSceneAdvisory)
{
    FSceneWithCamera world(1000, "Camera");
    const std::string path = writeDocument(R"({
 "duration": 30,
 "scene": "Content/Scenes/ShadowCascadeFarther.scene.json",
 "tracks": [
  {"entityId": 1000, "entity": "Camera", "component": "TransformComponent", "property": "_position",
   "keys": [{"frame": 0, "value": [0.0, 20.0, 80.0]}]}
 ]
})");

    EditorSequencePlayer player;
    ASSERT_TRUE(player.load(path)) << player.error();
    ASSERT_EQ(player.sequence().tracks.size(), 1u);
    ASSERT_TRUE(player.sequence().tracks.front().entityId.has_value());
    EXPECT_EQ(*player.sequence().tracks.front().entityId, 1000u);
    EXPECT_EQ(player.sequence().tracks.front().entity, "Camera");
    EXPECT_EQ(player.sequence().scene, "Content/Scenes/ShadowCascadeFarther.scene.json");

    // Old documents without entityId still parse.
    const std::string legacyPath = writeDocument(R"({
 "duration": 10,
 "tracks": [
  {"entity": "Camera", "component": "TransformComponent", "property": "position",
   "keys": [{"frame": 0, "value": [0.0, 0.0, 0.0]}]}
 ]
})",
                                                 "legacy.sequence.json");
    EditorSequencePlayer legacyPlayer;
    ASSERT_TRUE(legacyPlayer.load(legacyPath)) << legacyPlayer.error();
    EXPECT_FALSE(legacyPlayer.sequence().tracks.front().entityId.has_value());
}

/// The checkout's content directory, found by walking up from the test's
/// working directory. The full sweep runs every suite in one process, and other
/// suites may have changed the working directory or built the VFS with an
/// earlier one, so a relative path is not reliable here; an absolute path is.
std::filesystem::path repositoryContentRoot()
{
    std::error_code           ec;
    std::filesystem::path     directory = std::filesystem::current_path(ec);
    if (ec) {
        return {};
    }
    for (int depth = 0; depth < 8 && !directory.empty(); ++depth) {
        const std::filesystem::path candidate = directory / "Example/HelloMaterial/Content";
        if (std::filesystem::exists(candidate / "Sequences", ec)) {
            return candidate;
        }
        if (!directory.has_parent_path() || directory.parent_path() == directory) {
            break;
        }
        directory = directory.parent_path();
    }
    return {};
}

/// Add the directional light these documents also animate (id 1003) to an
/// existing fixture. Built by hand because loading a real .scene.json pulls the
/// whole asset pipeline in, which is a different gate.
void addDirectionalLight(FSceneWithCamera& world, uint64_t lightId = 1003)
{
    Node* light = world.scene.createNode3D("Directional Light");
    ASSERT_NE(light, nullptr);
    Entity* lightEntity = light->getEntity();
    lightEntity->getComponent<IDComponent>()->_id = UUID(lightId);
    lightEntity->addComponent<DirectionalLightComponent>();
}

/// Camera + light, the shape of every scene these documents were captured in.
struct FShadowSceneFixture
{
    FSceneWithCamera world{1000, "Camera"};

    FShadowSceneFixture()
    {
        world.camera->addComponent<CameraComponent>();
        addDirectionalLight(world);
    }
};

// Every migrated document declares the scene it belongs to, and binds to a
// scene with that identity. This is the migration's own check: a document whose
// scene field names another file would be refused by the very same path the
// editor uses.
TEST_F(SequenceBindingTest, MigratedDocumentsDeclareAndBindTheirScene)
{
    struct FExpectation
    {
        const char* document;
        const char* sceneStem;
    };
    const FExpectation expectations[] = {
        {"csm_slow", "ShadowCascadeFarther"},
        {"csm_pingpong_far", "ShadowCascadeFarther"},
        {"csm_pingpong", "ShadowCascadeHigh"},
        {"light_sweep", "ShadowCascadeHigh"},
        {"corner_sweep", "ShadowCornerProbe"},
    };

    const std::filesystem::path contentRoot = repositoryContentRoot();
    if (contentRoot.empty()) {
        GTEST_SKIP() << "repository content not found from the test working directory";
    }

    for (const FExpectation& expectation : expectations) {
        const std::filesystem::path path =
            contentRoot / "Sequences" / (std::string(expectation.document) + ".sequence.json");
        ASSERT_TRUE(std::filesystem::exists(path)) << path;

        FSequence document;
        std::string error;
        ASSERT_TRUE(loadSequence(path.string(), document, error)) << path << ": " << error;
        EXPECT_EQ(document.scene,
                  std::string("Scenes/") + expectation.sceneStem + ".scene.json")
            << path;

        // The document's own scene field, used as the current scene's identity,
        // must bind: that is "open it in the scene it belongs to".
        FShadowSceneFixture world;
        FCompiledSequence   compiled;
        ASSERT_TRUE(compileSequence(document, world.world.scene, compiled, error,
                                    (contentRoot / document.scene).string()))
            << path << ": " << error;
        EXPECT_TRUE(compiled.isCompiled());
        for (const FSequenceBinding& binding : compiled.bindings) {
            EXPECT_TRUE(binding.bById) << path; // migrated documents bind by id
        }
    }

    // The same document against a different scene is refused, which is the
    // whole point of recording the scene at all.
    FSequence document;
    std::string error;
    ASSERT_TRUE(loadSequence(
        (contentRoot / "Sequences" / "csm_slow.sequence.json").string(), document, error))
        << error;
    FShadowSceneFixture other;
    FCompiledSequence   refused;
    EXPECT_FALSE(compileSequence(document, other.world.scene, refused, error,
                                 (contentRoot / "Scenes/ShadowCascadeHigh.scene.json").string()));
    EXPECT_NE(error.find("ShadowCascadeHigh"), std::string::npos) << error;
}

// a) Ids are only unique inside a scene: the same uuid in another scene must be
// refused, not silently driven.
TEST_F(SequenceBindingTest, SameIdInAnotherSceneIsRefused)
{
    FSceneWithCamera alpha(1000, "Camera");
    FSceneWithCamera beta(1000, "Camera"); // same entity id, different scene

    FSequence document = slowCameraDocument();
    document.scene     = "Content/Scenes/Alpha.scene.json";

    FCompiledSequence compiled;
    std::string       error;
    EXPECT_FALSE(compileSequence(document, beta.scene, compiled, error, "Content/Scenes/Beta.scene.json"));
    std::cout << "[sequence scene refusal] " << error << std::endl;
    EXPECT_NE(error.find("Alpha.scene.json"), std::string::npos) << error;
    EXPECT_NE(error.find("Beta.scene.json"), std::string::npos) << error;
    EXPECT_NE(error.find("拒绝加载"), std::string::npos) << error;
    EXPECT_FALSE(compiled.isCompiled());

    // Nothing was written to either scene by the refused bind.
    EXPECT_FLOAT_EQ(alpha.transform->getPosition().z, 0.0f);
    EXPECT_FLOAT_EQ(beta.transform->getPosition().z, 0.0f);

    // b) The scene the document names binds with no complaint. A path and a
    // bare name identify the same scene, since only the file stem is compared.
    ASSERT_TRUE(compileSequence(document, alpha.scene, compiled, error, "Content/Scenes/Alpha.scene.json"))
        << error;
    EXPECT_TRUE(compiled.notes.empty());
    EXPECT_TRUE(compiled.isCompiled());
    ASSERT_TRUE(applyCompiledSequence(alpha.scene, compiled, 60).error.empty());
    EXPECT_FLOAT_EQ(alpha.transform->getPosition().z, 78.8f);

    FSceneWithCamera named(1000, "Camera");
    named.scene.setName("Alpha");
    FCompiledSequence byName;
    ASSERT_TRUE(compileSequence(document, named.scene, byName, error)) << error;
    EXPECT_TRUE(byName.isCompiled());
}

// d) The recording path goes through the legacy entry point. It must refuse a
// document from another scene just like the editor does -- and, crucially, must
// not write anything when it does.
TEST_F(SequenceBindingTest, RuntimeApplyRefusesADocumentFromAnotherScene)
{
    FSceneWithCamera world(1000, "Camera");
    world.scene.setName("ShadowCascadeHigh");

    FSequence document = slowCameraDocument();
    document.scene     = "Scenes/ShadowCascadeFarther.scene.json";

    // The identity the automation caller knows: the scene it loaded.
    EXPECT_EQ(applySequence(world.scene, document, 60, "Scenes/ShadowCascadeHigh.scene.json"), 0u);
    EXPECT_FLOAT_EQ(world.transform->getPosition().z, 0.0f);
    EXPECT_FLOAT_EQ(world.transform->getRotation().x, 0.0f);

    // Without an explicit identity the scene's own name still decides, which is
    // what makes the runtime path safe even for a caller that passes nothing.
    EXPECT_EQ(applySequence(world.scene, document, 60), 0u);
    EXPECT_FLOAT_EQ(world.transform->getPosition().z, 0.0f);

    // The same document against the scene it belongs to applies normally.
    world.scene.setName("ShadowCascadeFarther");
    EXPECT_EQ(applySequence(world.scene, document, 60), 2u);
    EXPECT_FLOAT_EQ(world.transform->getPosition().z, 78.8f);
}

// e) A scene document with no recorded name is identified by its file stem, so
// cross-scene checks have something to compare against.
TEST_F(SequenceBindingTest, SceneDocumentWithoutANameGetsItsFileStem)
{
    const std::filesystem::path scenePath = _dir / "StemNamed.scene.json";
    {
        std::ofstream stream(scenePath);
        ASSERT_TRUE(stream.is_open());
        stream << R"({"version": "1.0", "entities": []})";
    }

    Scene scene;
    ASSERT_EQ(scene.getName(), "Untitled Scene");
    SceneSerializer serializer(&scene);
    ASSERT_TRUE(serializer.loadFromFile(scenePath.string()));
    EXPECT_EQ(scene.getName(), "StemNamed");
}

// c) A document with no declared authoring scene loads, and says it could not
// be checked.
TEST_F(SequenceBindingTest, DocumentWithoutSceneLoadsWithAnUnverifiableNote)
{
    FSceneWithCamera world(1000, "Camera");
    const FSequence  document = slowCameraDocument(); // scene stays empty
    ASSERT_TRUE(document.scene.empty());

    FCompiledSequence compiled;
    std::string       error;
    ASSERT_TRUE(compileSequence(document, world.scene, compiled, error, "Content/Scenes/Anything.scene.json"))
        << error;
    EXPECT_TRUE(compiled.isCompiled());
    bool sawNote = false;
    for (const std::string& note : compiled.notes) {
        sawNote = sawNote || note.find("文档未声明作者场景") != std::string::npos;
    }
    EXPECT_TRUE(sawNote) << (compiled.notes.empty() ? "no notes" : compiled.notes.front());
    ASSERT_TRUE(applyCompiledSequence(world.scene, compiled, 60).error.empty());
    EXPECT_FLOAT_EQ(world.transform->getPosition().z, 78.8f);
}

} // namespace
} // namespace ya
