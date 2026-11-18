// SpriteAnimationSet is a shared .yaanim.json document: reflection parse and
// serialize, the same frame window as SpriteAnimationComponent, and one slot
// per path. `atlas` is the sheet texture the component displays from. Empty
// is legal (the sprite keeps its own texture) and is omitted from the file;
// a non-string atlas is rejected. The document does not check that the
// texture file exists.

#include "Core/Common/AssetTypeRegistry.h"
#include "Core/Common/SpriteAnimationSet.h"
#include "Core/System/VirtualFileSystem.h"
#include "Resource/AssetManager.h"
#include "AssetRefTestResolver.h"
#include "Scene2D/SpriteAnimationComponent.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>

namespace ya
{
namespace
{

class SpriteAnimationSetTest : public ::testing::Test
{
  protected:
    void SetUp() override
    {
        if (!VirtualFileSystem::get()) {
            VirtualFileSystem::init();
        }
        AssetManager::get()->clearCache();
        _previousResolver = getAssetRefResolver();
        setAssetRefResolver(&_resolver);
    }

    void TearDown() override
    {
        setAssetRefResolver(_previousResolver);
        AssetManager::get()->clearCache();
    }

    ya::test::FPathIdTestResolver _resolver;
    const IAssetRefResolver*      _previousResolver = nullptr;
};

// Every native document carries type/version/uuid; these cases care about the
// body, so the head is injected unless the payload already has one.
std::string withHeader(const std::string& body)
{
    if (body.find("\"type\"") != std::string::npos) {
        return body;
    }
    const std::string head =
        R"({"type":"SpriteAnimationSet","version":1,"uuid":"6f1c0a52-3d1e-4b7a-9c2e-1f0a5b3c7d9e",)";
    const size_t brace = body.find('{');
    return head + body.substr(brace + 1);
}

void expectRejected(const std::string& text, const std::string& needle)
{
    std::string error;
    const auto  parsed = parseSpriteAnimationSetJson(withHeader(text), error);
    EXPECT_EQ(parsed, nullptr);
    EXPECT_NE(error.find(needle), std::string::npos) << error;
}

const char* kHeroDocument = R"({
    "type": "SpriteAnimationSet",
    "version": 1,
    "uuid": "2cb9af94-bfcb-4417-be75-b6b43609a99c",
    "columns": 3,
    "rows": 4,
    "clips": [
        {"name": "idle_down", "frames": [1], "fps": 1.0, "bLoop": true},
        {"name": "walk_down", "frames": [0, 1, 2, 1], "fps": 8.0, "bLoop": false}
    ]
})";

TEST_F(SpriteAnimationSetTest, ExampleDocumentsMatchSerializerBytes)
{
    const char* paths[] = {
        "Example/2DRpgPrototype/Content/Animations/Hero.yaanim.json",
        "Example/2DRpgPrototype/Content/Animations/Npc.yaanim.json",
        "Example/2DRpgPrototype/Content/Animations/Chest.yaanim.json",
    };
    for (const char* path : paths) {
        std::ifstream input(path);
        ASSERT_TRUE(input.is_open()) << path;
        std::stringstream buffer;
        buffer << input.rdbuf();
        const std::string text = buffer.str();

        std::string error;
        const auto  parsed = parseSpriteAnimationSetJson(text, error);
        ASSERT_NE(parsed, nullptr) << path << ": " << error;
        EXPECT_EQ(text, serializeSpriteAnimationSetJson(*parsed)) << path;
    }
}

TEST_F(SpriteAnimationSetTest, ParseRoundTrip)
{
    std::string error;
    const auto  parsed = parseSpriteAnimationSetJson(kHeroDocument, error);
    ASSERT_NE(parsed, nullptr) << error;
    std::cerr << "DBG " << serializeSpriteAnimationSetJson(*parsed) << "\n";
    EXPECT_EQ(parsed->columns, 3);
    EXPECT_EQ(parsed->rows, 4);
    ASSERT_EQ(parsed->clips.size(), 2u);
    EXPECT_EQ(parsed->clips[0].name, "idle_down");
    EXPECT_EQ(parsed->clips[0].frames, std::vector<int32_t>({1}));
    EXPECT_FLOAT_EQ(parsed->clips[0].fps, 1.0f);
    EXPECT_TRUE(parsed->clips[0].bLoop);
    EXPECT_EQ(parsed->clips[1].name, "walk_down");
    EXPECT_EQ(parsed->clips[1].frames, (std::vector<int32_t>{0, 1, 2, 1}));
    EXPECT_FLOAT_EQ(parsed->clips[1].fps, 8.0f);
    EXPECT_FALSE(parsed->clips[1].bLoop);
    ASSERT_NE(parsed->findClip("walk_down"), nullptr);
    EXPECT_EQ(parsed->findClip("walk_down")->frames.size(), 4u);
    EXPECT_EQ(parsed->findClip("missing"), nullptr);
    EXPECT_FALSE(parsed->atlas.hasPath());

    const auto again = parseSpriteAnimationSetJson(serializeSpriteAnimationSetJson(*parsed), error);
    ASSERT_NE(again, nullptr) << error;
    EXPECT_EQ(again->columns, parsed->columns);
    EXPECT_EQ(again->rows, parsed->rows);
    ASSERT_EQ(again->clips.size(), parsed->clips.size());
    EXPECT_EQ(again->clips[1].frames, parsed->clips[1].frames);
    EXPECT_EQ(again->clips[1].bLoop, parsed->clips[1].bLoop);
}

TEST_F(SpriteAnimationSetTest, RejectsIllegalDocuments)
{
    expectRejected(R"({"columns": 0, "rows": 4, "clips": []})", ">= 1");
    expectRejected(R"({"rows": 4, "clips": []})", "columns");
    expectRejected(R"({"columns": 3, "rows": 4})", "clips");
    {
        std::string error;
        EXPECT_EQ(parseSpriteAnimationSetJson("{", error), nullptr);
        EXPECT_FALSE(error.empty()) << error;
    }
    expectRejected(
        R"({"columns": 3, "rows": 4, "clips": [
            {"name": "idle_down", "frames": [1], "fps": 1.0, "bLoop": true},
            {"name": "idle_down", "frames": [2], "fps": 1.0, "bLoop": true}
        ]})",
        "duplicate clip name");
    expectRejected(
        R"({"columns": 3, "rows": 4, "clips": [
            {"name": "", "frames": [1], "fps": 1.0, "bLoop": true}
        ]})",
        "non-empty");
    expectRejected(
        R"({"columns": 3, "rows": 4, "clips": [
            {"name": "idle_down", "frames": [], "fps": 1.0, "bLoop": true}
        ]})",
        "frames must be non-empty");
    expectRejected(
        R"({"columns": 3, "rows": 4, "clips": [
            {"name": "idle_down", "fps": 1.0, "bLoop": true}
        ]})",
        "frames");
    expectRejected(
        R"({"columns": 3, "rows": 4, "clips": [
            {"name": "idle_down", "frames": [12], "fps": 1.0, "bLoop": true}
        ]})",
        "frame out of range");
    expectRejected(
        R"({"columns": 3, "rows": 4, "clips": [
            {"name": "idle_down", "frames": [0], "fps": 0, "bLoop": true}
        ]})",
        "fps must be > 0");
    expectRejected(
        R"({"columns": 3, "rows": 4, "clips": [
            {"name": "idle_down", "frames": [0], "fps": -1.0, "bLoop": true}
        ]})",
        "fps must be > 0");
    expectRejected(
        R"({"columns": 3, "rows": 4, "clips": [
            {"name": "idle_down", "frames": [0], "fps": "fast", "bLoop": true}
        ]})",
        "fps");
    expectRejected(
        R"({"columns": 3, "rows": 4, "clips": [
            {"name": "idle_down", "frames": [0], "fps": 1.0, "bLoop": "yes"}
        ]})",
        "bLoop");
    expectRejected(
        R"({"atlas": 1, "columns": 3, "rows": 4, "clips": [
            {"name": "idle_down", "frames": [0], "fps": 1.0, "bLoop": true}
        ]})",
        "atlas");
}

TEST_F(SpriteAnimationSetTest, AtlasRoundTripOmitsEmpty)
{
    std::string error;
    const auto  missing = parseSpriteAnimationSetJson(kHeroDocument, error);
    ASSERT_NE(missing, nullptr) << error;
    EXPECT_FALSE(missing->atlas.hasPath());
    EXPECT_EQ(serializeSpriteAnimationSetJson(*missing).find("\"atlas\""), std::string::npos);

    const AssetId textureId = AssetId::generate();
    missing->atlas.setAssetId(textureId, "ProjectContent://Textures/hero_walk.png");
    EXPECT_TRUE(test::writesIdentity(missing->atlas));
    const std::string withAtlas = serializeSpriteAnimationSetJson(*missing);
    EXPECT_NE(withAtlas.find("\"atlas\""), std::string::npos);
    EXPECT_NE(withAtlas.find(textureId.toString()), std::string::npos);
    const auto again = parseSpriteAnimationSetJson(withAtlas, error);
    ASSERT_NE(again, nullptr) << error;
    EXPECT_EQ(again->atlas.getAssetId(), textureId);
    EXPECT_EQ(again->atlas.getPath(), "ProjectContent://Textures/hero_walk.png");

    again->atlas = TextureRef{};
    EXPECT_EQ(serializeSpriteAnimationSetJson(*again).find("\"atlas\""), std::string::npos);
    const auto emptyAtlas =
        parseSpriteAnimationSetJson(withHeader(R"({"atlas": {}, "columns": 1, "rows": 1, "clips": []})"), error);
    ASSERT_NE(emptyAtlas, nullptr) << error;
    EXPECT_FALSE(emptyAtlas->atlas.hasPath());
}

TEST_F(SpriteAnimationSetTest, FpsAndLoopDefaultWhenOmitted)
{
    std::string error;
    const auto  parsed = parseSpriteAnimationSetJson(withHeader(R"({
        "columns": 3,
        "rows": 4,
        "clips": [ {"name": "idle_down", "frames": [1]} ]
    })"),
                                                    error);
    ASSERT_NE(parsed, nullptr) << error;
    ASSERT_EQ(parsed->clips.size(), 1u);
    EXPECT_FLOAT_EQ(parsed->clips[0].fps, 8.0f);
    EXPECT_TRUE(parsed->clips[0].bLoop);
}

TEST(SpriteAnimationSetFrameRect, MatchesSpriteAnimationComponent)
{
    test::FPathIdTestResolver resolver;
    test::FPathIdTestScope    scope(&resolver);
    auto* store = AssetTypeRegistry::get().store<SpriteAnimationSet>();
    ASSERT_NE(store, nullptr);
    const int32_t grids[][2] = {{3, 4}, {1, 1}, {4, 1}, {0, 4}, {2, 0}};
    for (const auto& grid : grids) {
        auto set     = std::make_shared<SpriteAnimationSet>();
        set->columns = grid[0];
        set->rows    = grid[1];
        const std::string name = "frame-rect-" + std::to_string(grid[0]) + "x" + std::to_string(grid[1]);
        store->registerAsset(name, set);

        SpriteAnimationComponent component;
        component.animation = SpriteAnimationSetRef(name);
        const int32_t last = grid[0] > 0 && grid[1] > 0 ? grid[0] * grid[1] : 0;
        for (int32_t frame = -1; frame <= last; ++frame) {
            const glm::vec4 fromSet       = set->frameRect(frame);
            const glm::vec4 fromComponent = component.frameRect(frame);
            EXPECT_FLOAT_EQ(fromSet.x, fromComponent.x) << frame;
            EXPECT_FLOAT_EQ(fromSet.y, fromComponent.y) << frame;
            EXPECT_FLOAT_EQ(fromSet.z, fromComponent.z) << frame;
            EXPECT_FLOAT_EQ(fromSet.w, fromComponent.w) << frame;
        }
        store->unload(name);
    }
}

TEST_F(SpriteAnimationSetTest, MissingFileIsSharedFailedSlot)
{
    constexpr const char* kMissing = "ProjectContent://Animations/__sprite_anim_missing.yaanim.json";

    SpriteAnimationSetRef first(kMissing);
    EXPECT_TRUE(test::writesIdentity(first));
    SpriteAnimationSetRef copy = first;
    SpriteAnimationSetRef second;
    second.setPath(kMissing);

    ASSERT_NE(first._handle, nullptr);
    EXPECT_EQ(first._handle, copy._handle);
    EXPECT_EQ(first._handle, second._handle);
    EXPECT_EQ(first.getResolveState(), EAssetResolveState::Failed);
    EXPECT_FALSE(first.isLoaded());
    EXPECT_EQ(first.get(), nullptr);
    EXPECT_EQ(first._handle->generation, 1u);
    IDocumentAssetStore<SpriteAnimationSet>* sets = AssetTypeRegistry::get().store<SpriteAnimationSet>();
    ASSERT_NE(sets, nullptr);
    EXPECT_FALSE(sets->isLoaded(kMissing));
    EXPECT_EQ(sets->get(kMissing), nullptr);
}

TEST_F(SpriteAnimationSetTest, MountSpellingsShareOneSlot)
{
    auto* vfs = VirtualFileSystem::get();
    ASSERT_NE(vfs, nullptr);
    const auto dir = std::filesystem::temp_directory_path() / "ya-sprite-animation-set-slots";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir / "Content" / "Animations");
    vfs->mount("Project", dir, 1);
    vfs->mount("ProjectContent", dir / "Content", 0);

    // Two spellings of one file, the shallow one through the project root: the table
    // answers one canonical spelling, so both refs land in the same slot.
    SpriteAnimationSetRef shallow("Project://Content/Animations/Hero.yaanim.json");
    SpriteAnimationSetRef direct("ProjectContent://Animations/Hero.yaanim.json");
    EXPECT_TRUE(test::writesIdentity(direct));

    EXPECT_EQ(shallow.getPath(), "ProjectContent://Animations/Hero.yaanim.json");
    EXPECT_EQ(direct.getPath(), shallow.getPath());
    ASSERT_NE(shallow._handle, nullptr);
    EXPECT_EQ(shallow._handle, direct._handle);
    EXPECT_EQ(shallow.getResolveState(), EAssetResolveState::Failed);

    vfs->unmount("Project");
    vfs->unmount("ProjectContent");
    std::filesystem::remove_all(dir);
}

TEST_F(SpriteAnimationSetTest, ParsedDocumentIsSharedAcrossRefs)
{
    auto* vfs = VirtualFileSystem::get();
    ASSERT_NE(vfs, nullptr);

    const auto dir = std::filesystem::temp_directory_path() / "ya-sprite-animation-set-test";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    vfs->unmount("YaAnimTest");
    vfs->mount("YaAnimTest", dir);

    SpriteAnimationSet authored;
    authored.columns = 3;
    authored.rows    = 4;
    authored.clips.push_back(SpriteAnimationClip{
        .name   = "idle_down",
        .frames = {1},
        .fps    = 1.0f,
        .bLoop  = true,
    });
    vfs->saveToFile("YaAnimTest://hero.yaanim.json", serializeSpriteAnimationSetJson(authored));

    SpriteAnimationSetRef first("YaAnimTest://hero.yaanim.json");
    EXPECT_TRUE(test::writesIdentity(first));
    SpriteAnimationSetRef second("YaAnimTest://hero.yaanim.json");

    ASSERT_NE(first._handle, nullptr);
    EXPECT_EQ(first._handle, second._handle);
    EXPECT_EQ(first.getResolveState(), EAssetResolveState::Ready);
    EXPECT_TRUE(first.isLoaded());
    ASSERT_NE(first.get(), nullptr);
    EXPECT_EQ(first.get(), second.get());
    EXPECT_EQ(first.get()->columns, 3);
    EXPECT_EQ(first.get()->rows, 4);
    ASSERT_EQ(first.get()->clips.size(), 1u);
    EXPECT_EQ(first.get()->clips[0].name, "idle_down");
    EXPECT_TRUE(AssetTypeRegistry::get().store<SpriteAnimationSet>()->isLoaded("YaAnimTest://hero.yaanim.json"));

    vfs->unmount("YaAnimTest");
    std::filesystem::remove_all(dir);
}

TEST_F(SpriteAnimationSetTest, EmptyPathBindsNothing)
{
    SpriteAnimationSetRef empty;
    EXPECT_EQ(empty.getResolveState(), EAssetResolveState::Empty);
    EXPECT_EQ(empty._handle, nullptr);
    EXPECT_FALSE(empty.isLoaded());
}

} // namespace
} // namespace ya


