// RR0 scene and asset resave baseline. Reads tracked Example files and never
// writes them back. The recorded hash is FNV-1a of the first
// deserialize → serialize text. A second round must produce the same text.
//
// The canonical bytes live in the Scene module (SceneCanonicalBytes.h), NOT in
// this validator: a validator that also owns the writer would be hashing its own
// output, and one inherited YA_RESAVE_WRITE=1 would rewrite the very files it judges.

#include "Core/Common/AssetRefJson.h"
#include "Core/Common/JsonFormat.h"
#include "Core/Common/SpriteAnimationSet.h"
#include "Core/Common/Tileset.h"
#include "Core/Reflection/DeferredInitializer.h"
#include "Core/Reflection/ReflectionSerializer.h"
#include "Core/System/VirtualFileSystem.h"
#include "GUI/Widgets/UIDocument.h"
#include "Scene/Serialization/SceneCanonicalBytes.h"
#include "TestSource.h"
#include "AssetRefTestResolver.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>

namespace ya::rr0
{
namespace
{

void prepareFilesystem()
{
    if (!VirtualFileSystem::get()) {
        VirtualFileSystem::init();
    }
    reflection::DeferredInitializerQueue::instance().executeAll();
}

[[nodiscard]] std::string readRepoFile(const char* relative)
{
    const std::filesystem::path path = ya::test::repoRoot() / relative;
    std::ifstream               in(path);
    EXPECT_TRUE(in.good()) << path.string();
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

[[nodiscard]] uint64_t fnv1a(std::string_view text)
{
    uint64_t hash = 14695981039346656037ull;
    for (unsigned char byte : text) {
        hash ^= byte;
        hash *= 1099511628211ull;
    }
    return hash;
}

[[nodiscard]] std::string hexHash(std::string_view text)
{
    return std::format("{:016x}", fnv1a(text));
}

[[nodiscard]] std::string resaveScene(const char* relative)
{
    return serializeSceneToCanonicalBytes((ya::test::repoRoot() / relative).string());
}

void expectSameText(const char* relative, std::string_view first, std::string_view second)
{
    if (first == second) {
        return;
    }
    const size_t limit = std::min(first.size(), second.size());
    size_t       index = 0;
    while (index < limit && first[index] == second[index]) {
        ++index;
    }
    ADD_FAILURE() << relative << " resave is not idempotent (" << first.size() << " vs " << second.size()
                  << " bytes, first difference at " << index << ")\n"
                  << std::string(first.substr(index, 180)) << "\n---\n"
                  << std::string(second.substr(index, 180));
}

void expectIdempotentHash(const char* relative, std::string_view first, const char* expectedHash)
{
    const std::string second = sceneDocumentToCanonicalBytes(nlohmann::json::parse(first));
    expectSameText(relative, first, second);
    EXPECT_EQ(hexHash(first), expectedHash) << relative << " hash " << hexHash(first);
}

struct SceneBaseline
{
    const char* path;
    const char* hash;
};

constexpr SceneBaseline kScenes[] = {
    {"Example/2DRpgPrototype/Content/Scenes/House.scene.json", "294c5beb43123aa0"},
    {"Example/2DRpgPrototype/Content/Scenes/PropertyOverride.scene.json", "2c7db1b9c33abc97"},
    {"Example/2DRpgPrototype/Content/Scenes/Town.scene.json", "6319fd5e5b9a2ff5"},
    {"Example/2DRpgPrototype/Content/Scenes/TownLarge.scene.json", "6fba3b9467d63445"},
    {"Example/GreedySnake/Content/Scenes/GreedySnake.scene.json", "4d565b7df18298b3"},
    {"Example/HelloMaterial/Content/Scenes/HelloMaterial.scene.json", "f8d5ab15e5262069"},
    {"Example/PerfLab/Content/Scenes/Lights_50.scene.json", "3d0c3ef80d8e4f70"},
    {"Example/PerfLab/Content/Scenes/Lights_200.scene.json", "c5a41b8d963283b4"},
    {"Example/PerfLab/Content/Scenes/Lights_500.scene.json", "a6f614620e857b94"},
    {"Example/PerfLab/Content/Scenes/Meshes_1000.scene.json", "7a872c671d7a78fa"},
    {"Example/PerfLab/Content/Scenes/Sponza.scene.json", "e601b8f1f6e240b8"},
    {"Example/PerfLab/Content/Scenes/Sprites_500.scene.json", "0bc0497ca213af12"},
};

constexpr SceneBaseline kHeavyScenes[] = {
    {"Example/PerfLab/Content/Scenes/Meshes_5000.scene.json", "f94881a6c8ec3b6a"},
    {"Example/PerfLab/Content/Scenes/Meshes_10000.scene.json", "f08247fa082d8852"},
    {"Example/PerfLab/Content/Scenes/Sprites_2000.scene.json", "ded3b6db92bb0712"},
    {"Example/PerfLab/Content/Scenes/Sprites_5000.scene.json", "f8bddd20270ad37d"},
};

constexpr const char* kAnimationSets[] = {
    "Example/2DRpgPrototype/Content/Animations/Chest.yaanim.json",
    "Example/2DRpgPrototype/Content/Animations/Hero.yaanim.json",
    "Example/2DRpgPrototype/Content/Animations/Npc.yaanim.json",
};

constexpr const char* kAnimationHashes[] = {"d986d0c827d3f4b1", "a4a3f9202b4e5d14", "8bb1eb4bd1e93390"};

constexpr const char* kUiDocuments[] = {
    "Example/2DRpgPrototype/Content/UI/Dialogue.yaui.json",
    "Example/GreedySnake/Content/UI/GameOver.yaui.json",
    "Example/GreedySnake/Content/UI/HUD.yaui.json",
    "Example/GreedySnake/Content/UI/Settings.yaui.json",
    "Example/HelloMaterial/Content/UI/Panel1.yaui.json",
    "Example/HelloMaterial/Content/UI/Panel2.yaui.json",
};

constexpr const char* kUiHashes[] = {
    "5cec26337fc22061",
    "07bf34c7ce8dc682",
    "e62b81615b665bba",
    "1874ba5c4eb3b904",
    "7878cd8986966a33",
    "a50599cedebc3826",
};

constexpr const char* kTilesets[] = {
    "Example/2DRpgPrototype/Content/Tilesets/town.yatileset.json",
    "Example/PerfLab/Content/Tilesets/town.yatileset.json",
};

constexpr const char* kTilesetAtlasHashes[] = {"f161f0394a7538fb", "b5c41be42a463fda"};

[[nodiscard]] std::string resaveAnimation(const char* relative)
{
    std::string error;
    const auto  set = parseSpriteAnimationSetJson(readRepoFile(relative), error);
    EXPECT_NE(set, nullptr) << relative << " " << error;
    if (!set) {
        return {};
    }
    return serializeSpriteAnimationSetJson(*set);
}

[[nodiscard]] std::string resaveUi(const char* relative)
{
    const auto document = UIDocument::fromJson(nlohmann::json::parse(readRepoFile(relative)));
    EXPECT_NE(document, nullptr) << relative;
    if (!document) {
        return {};
    }
    const UIElementRef live = document->instantiate();
    EXPECT_TRUE(static_cast<bool>(live)) << relative;
    if (!live) {
        return {};
    }
    const auto saved = UIDocument::fromWidget(*live);
    EXPECT_NE(saved, nullptr) << relative;
    if (!saved) {
        return {};
    }
    return dumpJsonCompactLeaves(saved->toJson());
}

[[nodiscard]] std::string resaveTilesetAtlas(const char* relative)
{
    std::string error;
    const auto  tileset = parseTilesetJson(readRepoFile(relative), error);
    EXPECT_NE(tileset, nullptr) << relative << " " << error;
    if (!tileset) {
        return {};
    }
    const nlohmann::json atlas = serializeAssetRefJson(tileset->atlas);
    return dumpJsonCompactLeaves(atlas);
}

} // namespace

// Prefab and asset references in the tracked scenes need an identity source.
// Keep it scoped to each test so the engine resolver is restored afterwards.
class ReflectionSceneResaveFixture : public ::testing::Test
{
  protected:
    void SetUp() override { prepareFilesystem(); }

  private:
    test::FPathIdTestResolver resolver_;
    test::FPathIdTestScope    resolverScope_{&resolver_};
};

TEST_F(ReflectionSceneResaveFixture, TrackedScenesMatchBaseline)
{
    prepareFilesystem();
    for (const SceneBaseline& scene : kScenes) {
        SCOPED_TRACE(scene.path);
        const std::string first = resaveScene(scene.path);
        expectIdempotentHash(scene.path, first, scene.hash);
    }
}

// The write path (a scene document fed to the serializer) and the validation path (a scene file read off disk) must
// land on the exact same bytes for the same document. This is the gate that lets the resave tool serialize through
// the one function without drifting from what the baseline hashes: if the two entries disagree, one is a second
// writer judging its own output.
TEST_F(ReflectionSceneResaveFixture, WritePathBytesMatchValidationPath)
{
    prepareFilesystem();
    for (const SceneBaseline& scene : kScenes) {
        SCOPED_TRACE(scene.path);
        const std::string viaValidation = serializeSceneToCanonicalBytes((ya::test::repoRoot() / scene.path).string());
        const std::string viaWrite      = sceneDocumentToCanonicalBytes(nlohmann::json::parse(readRepoFile(scene.path)));
        ASSERT_EQ(viaValidation, viaWrite) << scene.path;
    }
}

// Each stress scene is its own test. First-pass resave on this machine was
// 374–849 ms, and the second round stayed under 2 s, so they run in the
// default suite.
TEST_F(ReflectionSceneResaveFixture, PerfLabMeshes5000)
{
    prepareFilesystem();
    const std::string first = resaveScene(kHeavyScenes[0].path);
    expectIdempotentHash(kHeavyScenes[0].path, first, kHeavyScenes[0].hash);
}

TEST_F(ReflectionSceneResaveFixture, PerfLabMeshes10000)
{
    prepareFilesystem();
    const std::string first = resaveScene(kHeavyScenes[1].path);
    expectIdempotentHash(kHeavyScenes[1].path, first, kHeavyScenes[1].hash);
}

TEST_F(ReflectionSceneResaveFixture, PerfLabSprites2000)
{
    prepareFilesystem();
    const std::string first = resaveScene(kHeavyScenes[2].path);
    expectIdempotentHash(kHeavyScenes[2].path, first, kHeavyScenes[2].hash);
}

TEST_F(ReflectionSceneResaveFixture, PerfLabSprites5000)
{
    prepareFilesystem();
    const std::string first = resaveScene(kHeavyScenes[3].path);
    expectIdempotentHash(kHeavyScenes[3].path, first, kHeavyScenes[3].hash);
}

TEST_F(ReflectionSceneResaveFixture, SpriteAnimationSetsMatchBaseline)
{
    prepareFilesystem();
    for (size_t index = 0; index < std::size(kAnimationSets); ++index) {
        SCOPED_TRACE(kAnimationSets[index]);
        const std::string first = resaveAnimation(kAnimationSets[index]);
        ASSERT_FALSE(first.empty());
        std::string error;
        const auto  again = parseSpriteAnimationSetJson(first, error);
        ASSERT_NE(again, nullptr) << error;
        expectSameText(kAnimationSets[index], first, serializeSpriteAnimationSetJson(*again));
        EXPECT_EQ(hexHash(first), kAnimationHashes[index]) << kAnimationSets[index] << " hash " << hexHash(first);
    }
}

TEST_F(ReflectionSceneResaveFixture, UiDocumentsMatchBaseline)
{
    prepareFilesystem();
    for (size_t index = 0; index < std::size(kUiDocuments); ++index) {
        SCOPED_TRACE(kUiDocuments[index]);
        const std::string first = resaveUi(kUiDocuments[index]);
        ASSERT_FALSE(first.empty());
        const auto document = UIDocument::fromJson(nlohmann::json::parse(first));
        ASSERT_NE(document, nullptr);
        const UIElementRef live = document->instantiate();
        ASSERT_TRUE(static_cast<bool>(live));
        const auto saved = UIDocument::fromWidget(*live);
        ASSERT_NE(saved, nullptr);
        expectSameText(kUiDocuments[index], first, dumpJsonCompactLeaves(saved->toJson()));
        EXPECT_EQ(hexHash(first), kUiHashes[index]) << kUiDocuments[index] << " hash " << hexHash(first);
    }
}

TEST_F(ReflectionSceneResaveFixture, TilesetAtlasReflectionMatchesBaseline)
{
    prepareFilesystem();
    for (size_t index = 0; index < std::size(kTilesets); ++index) {
        SCOPED_TRACE(kTilesets[index]);
        const std::string first = resaveTilesetAtlas(kTilesets[index]);
        ASSERT_FALSE(first.empty());
        TextureRef slot;
        deserializeAssetRefJson(slot, nlohmann::json::parse(first));
        const std::string second = dumpJsonCompactLeaves(serializeAssetRefJson(slot));
        expectSameText(kTilesets[index], first, second);
        EXPECT_EQ(hexHash(first), kTilesetAtlasHashes[index]) << kTilesets[index] << " hash " << hexHash(first);
    }
}

} // namespace ya::rr0

