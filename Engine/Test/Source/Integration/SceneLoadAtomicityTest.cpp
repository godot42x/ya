#include "Core/Reflection/DeferredInitializer.h"
#include "Core/System/VirtualFileSystem.h"
#include "Scene/Core/Scene.h"
#include "Scene/Serialization/SceneSerializer.h"
#include "Scene3D/TransformComponent.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

namespace ya
{
namespace
{

void ensureSceneReflectionReady()
{
    static bool ready = false;
    if (!ready) {
        reflection::DeferredInitializerQueue::instance().executeAll();
        ready = true;
    }
}

void ensureSceneVfs()
{
    if (VirtualFileSystem::get() == nullptr) {
        VirtualFileSystem::init();
    }
}

/// A throwaway scene document on disk: a legal JSON shell the serializer
/// produced, so a rejected load is about the payload, not the envelope.
struct FSceneDocumentFile
{
    std::filesystem::path path;

    FSceneDocumentFile()
    {
        static int counter = 0;
        const auto stamp =
            std::chrono::steady_clock::now().time_since_epoch().count();
        path = std::filesystem::temp_directory_path() /
               ("ya-scene-atomicity-" + std::to_string(stamp) + "-" +
                std::to_string(counter++) + ".scene.json");
    }

    ~FSceneDocumentFile()
    {
        std::error_code ec;
        std::filesystem::remove(path, ec);
    }

    void write(const nlohmann::json& document) const
    {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out << document.dump(2);
    }
};

} // namespace

// Ledge line 565: a rejected scene load must not gut the scene the caller
// already had open. loadFromFile used to clear the target inside deserialize()
// before it knew the whole document decoded, so a failure partway through the
// entity list destroyed the old scene and left a half-built replacement behind
// while only reporting false. The scene must stay byte-for-byte intact.
TEST(SceneLoadAtomicityTest, RejectedLoadKeepsPreviousSceneIntact)
{
    ensureSceneReflectionReady();
    ensureSceneVfs();

    // The live scene the caller already has open: two entities whose authored
    // transforms must survive a failed load unchanged.
    Scene live("LiveScene");
    auto* keep1 = live.createNode3D("Keep1", live.getRootNode());
    auto* keep2 = live.createNode3D("Keep2", live.getRootNode());
    ASSERT_NE(keep1, nullptr);
    ASSERT_NE(keep2, nullptr);
    auto* keep1Transform = keep1->getEntity()->getComponent<TransformComponent>();
    ASSERT_NE(keep1Transform, nullptr);
    keep1Transform->setPosition({1.5f, -2.5f, 3.5f});
    const glm::vec3 authoredPosition = keep1Transform->getPosition();
    const uint32_t  countBefore      = live.entityCount();
    ASSERT_GT(countBefore, 0u);

    // A legal document whose second entity carries a component payload this
    // build cannot decode. The first entity decodes first, so the failure is
    // genuinely mid-document rather than a document rejected up front.
    Scene replacement("Replacement");
    ASSERT_NE(replacement.createNode3D("NewA", replacement.getRootNode()), nullptr);
    ASSERT_NE(replacement.createNode3D("NewB", replacement.getRootNode()), nullptr);
    SceneSerializer documentSerializer(&replacement);
    nlohmann::json  badDocument = documentSerializer.serialize();
    ASSERT_GE(badDocument["entities"].size(), 2u);
    badDocument["entities"][1]["components"]["ThisComponentDoesNotExist"] =
        nlohmann::json::object();

    FSceneDocumentFile file;
    file.write(badDocument);

    SceneSerializer loader(&live);
    EXPECT_FALSE(loader.loadFromFile(file.path.string()));

    // Old scene unchanged: same count, same entities, same content.
    EXPECT_EQ(live.entityCount(), countBefore);
    Entity* keep1After = live.getEntityByName("Keep1");
    ASSERT_NE(keep1After, nullptr);
    auto* keep1TransformAfter = keep1After->getComponent<TransformComponent>();
    ASSERT_NE(keep1TransformAfter, nullptr);
    EXPECT_FLOAT_EQ(keep1TransformAfter->getPosition().x, authoredPosition.x);
    EXPECT_FLOAT_EQ(keep1TransformAfter->getPosition().y, authoredPosition.y);
    EXPECT_FLOAT_EQ(keep1TransformAfter->getPosition().z, authoredPosition.z);
    EXPECT_NE(live.getEntityByName("Keep2"), nullptr);
    // Nothing from the rejected document leaked in.
    EXPECT_EQ(live.getEntityByName("NewA"), nullptr);
    EXPECT_EQ(live.getEntityByName("NewB"), nullptr);
}

// The guard against "reject everything" passing the test above: a valid
// document must still replace the live scene content completely.
TEST(SceneLoadAtomicityTest, ValidLoadReplacesPreviousScene)
{
    ensureSceneReflectionReady();
    ensureSceneVfs();

    Scene replacement("Replacement");
    auto* replacedNode = replacement.createNode3D("Replaced", replacement.getRootNode());
    ASSERT_NE(replacedNode, nullptr);
    auto* replacedTransform = replacedNode->getEntity()->getComponent<TransformComponent>();
    ASSERT_NE(replacedTransform, nullptr);
    replacedTransform->setPosition({7.0f, 8.0f, 9.0f});
    SceneSerializer documentSerializer(&replacement);
    const nlohmann::json goodDocument = documentSerializer.serialize();

    FSceneDocumentFile file;
    file.write(goodDocument);

    Scene live("LiveScene");
    ASSERT_NE(live.createNode3D("Keep1", live.getRootNode()), nullptr);

    SceneSerializer loader(&live);
    ASSERT_TRUE(loader.loadFromFile(file.path.string()));

    EXPECT_EQ(live.getEntityByName("Keep1"), nullptr);
    Entity* replaced = live.getEntityByName("Replaced");
    ASSERT_NE(replaced, nullptr);
    auto* replacedAfter = replaced->getComponent<TransformComponent>();
    ASSERT_NE(replacedAfter, nullptr);
    EXPECT_FLOAT_EQ(replacedAfter->getPosition().x, 7.0f);
    EXPECT_FLOAT_EQ(replacedAfter->getPosition().y, 8.0f);
    EXPECT_FLOAT_EQ(replacedAfter->getPosition().z, 9.0f);
}

} // namespace ya
