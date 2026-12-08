#include "Core/Common/AssetTypeRegistry.h"
#include "Core/Common/SpriteAnimationSet.h"
#include "Core/Reflection/DeferredInitializer.h"
#include "ECS/Entity.h"
#include "Scene/Core/Scene.h"
#include "Scene/Serialization/SceneSerializer.h"
#include "Scene2D/Sprite2DComponent.h"
#include "Scene2D/SpriteAnimationComponent.h"
#include "Scene2D/SpriteAnimationSystem.h"
#include "Core/System/VirtualFileSystem.h"
#include "RHI/Core/Texture.h"
#include "AssetRefTestResolver.h"

#include <gtest/gtest.h>

#include <nlohmann/json.hpp>

#include <array>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <optional>
#include <sstream>
#include <string>

namespace ya
{

namespace
{

void ensureReflectionReady()
{
    static bool bInitialized = false;
    if (!bInitialized) {
        reflection::DeferredInitializerQueue::instance().executeAll();
        bInitialized = true;
    }
}

constexpr const char* kHeroAsset = "sprite-anim-hero";

std::shared_ptr<SpriteAnimationSet> makeHeroSet()
{
    auto set     = std::make_shared<SpriteAnimationSet>();
    set->columns = 3;
    set->rows    = 4;
    set->clips   = {
        {.name = "idle", .frames = {1}, .fps = 1.0f, .bLoop = true},
        {.name = "walk", .frames = {0, 1, 2, 1}, .fps = 10.0f, .bLoop = true},
        {.name = "swing", .frames = {3, 4, 5}, .fps = 10.0f, .bLoop = false},
    };
    return set;
}

// Path<->id resolver for Core-only tests: document asset stores are path keyed,
// so a ref built from a path resolves through this instead of the engine's
// content scanner. Resolves no textures/models (those suites install their own).
struct FPathAssetRefResolver final : IAssetRefResolver
{
    mutable std::map<std::string, AssetId> pathToId;
    mutable std::map<AssetId, std::string> idToPath;

    AssetSlotHandle acquire(type_index_t refType, const AssetId& id) const override
    {
        const std::optional<AssetTypeDesc> desc = AssetTypeRegistry::get().findByRefType(refType);
        if (!desc || desc->store == nullptr) {
            return {};
        }
        const std::optional<std::string> path = pathForUuid(id);
        return path ? desc->store->acquireErased(*path) : AssetSlotHandle{};
    }

    std::optional<std::string> pathForUuid(const AssetId& id) const override
    {
        const auto it = idToPath.find(id);
        if (it == idToPath.end()) {
            return std::nullopt;
        }
        return it->second;
    }

    std::optional<AssetId> uuidForPath(const std::string& path) const override
    {
        const auto it = pathToId.find(path);
        if (it != pathToId.end()) {
            return it->second;
        }
        const AssetId id = AssetId::generate();
        pathToId[path] = id;
        idToPath[id]   = path;
        return id;
    }
};

// A 3x4 hero sheet registered in memory: frame = row * 3 + column, the walk
// cycle revisits the stand frame.
struct FHeroFixture
{
    Scene                     scene{"SpriteAnimationScene"};
    Sprite2DComponent*        sprite    = nullptr;
    SpriteAnimationComponent* animation = nullptr;
    FPathAssetRefResolver     pathResolver;
    const IAssetRefResolver*  previousResolver = nullptr;

    FHeroFixture()
    {
        previousResolver = getAssetRefResolver();
        setAssetRefResolver(&pathResolver);
        ensureReflectionReady();
        auto* store = AssetTypeRegistry::get().store<SpriteAnimationSet>();
        store->registerAsset(kHeroAsset, makeHeroSet());

        Node*   node   = scene.createNode3D("Hero", scene.getRootNode());
        Entity* entity = node->getEntity();
        sprite         = entity->addComponent<Sprite2DComponent>();
        animation      = entity->addComponent<SpriteAnimationComponent>();
        animation->animation = SpriteAnimationSetRef(kHeroAsset);
        EXPECT_TRUE(test::writesIdentity(animation->animation));
    }

    ~FHeroFixture()
    {
        setAssetRefResolver(previousResolver);
    }
};

} // namespace

TEST(SpriteAnimationTest, FrameRectIsRowMajorFromTheTopLeft)
{
    FHeroFixture hero;
    const glm::vec4 frame4 = hero.animation->frameRect(4); // column 1, row 1
    EXPECT_FLOAT_EQ(frame4.x, 1.0f / 3.0f);
    EXPECT_FLOAT_EQ(frame4.y, 0.25f);
    EXPECT_FLOAT_EQ(frame4.z, 2.0f / 3.0f);
    EXPECT_FLOAT_EQ(frame4.w, 0.5f);

    EXPECT_EQ(hero.animation->frameRect(-1), glm::vec4(0.0f));
    EXPECT_EQ(hero.animation->frameRect(12), glm::vec4(0.0f));
}

TEST(SpriteAnimationTest, PlayShowsTheFirstFrameImmediately)
{
    FHeroFixture hero;
    EXPECT_TRUE(hero.animation->play("walk"));
    EXPECT_EQ(hero.sprite->uvRect, hero.animation->frameRect(0));
    EXPECT_TRUE(hero.animation->isPlaying());
    EXPECT_EQ(hero.animation->currentClip(), "walk");
}

TEST(SpriteAnimationTest, UnknownClipFailsAndLeavesTheSpriteAlone)
{
    FHeroFixture hero;
    const glm::vec4 before = hero.sprite->uvRect;
    EXPECT_FALSE(hero.animation->play("fly"));
    EXPECT_EQ(hero.sprite->uvRect, before);
    EXPECT_FALSE(hero.animation->isPlaying());
}

TEST(SpriteAnimationTest, PlayingTheRunningClipDoesNotRestartIt)
{
    FHeroFixture hero;
    hero.animation->play("walk");
    hero.animation->advance(0.25f); // frame 2 of {0, 1, 2, 1}
    EXPECT_EQ(hero.sprite->uvRect, hero.animation->frameRect(2));

    hero.animation->play("walk");
    EXPECT_EQ(hero.sprite->uvRect, hero.animation->frameRect(2));

    hero.animation->play("idle");
    EXPECT_EQ(hero.sprite->uvRect, hero.animation->frameRect(1));
}

TEST(SpriteAnimationTest, LoopWrapsAndNonLoopHoldsTheLastFrame)
{
    FHeroFixture hero;
    hero.animation->play("walk");
    hero.animation->advance(0.45f); // frame index 4 wraps to 0
    EXPECT_EQ(hero.sprite->uvRect, hero.animation->frameRect(0));
    EXPECT_TRUE(hero.animation->isPlaying());

    hero.animation->play("swing");
    hero.animation->advance(1.0f);
    EXPECT_EQ(hero.sprite->uvRect, hero.animation->frameRect(5));
    EXPECT_FALSE(hero.animation->isPlaying());

    // A finished one-shot restarts when played again.
    EXPECT_TRUE(hero.animation->play("swing"));
    EXPECT_EQ(hero.sprite->uvRect, hero.animation->frameRect(3));
    EXPECT_TRUE(hero.animation->isPlaying());
}

TEST(SpriteAnimationTest, SetFrameStopsAndShowsThatFrame)
{
    FHeroFixture hero;
    hero.animation->play("walk");
    hero.animation->setFrame(7);
    EXPECT_FALSE(hero.animation->isPlaying());
    EXPECT_TRUE(hero.animation->currentClip().empty());
    EXPECT_EQ(hero.sprite->uvRect, hero.animation->frameRect(7));
    hero.animation->advance(1.0f);
    EXPECT_EQ(hero.sprite->uvRect, hero.animation->frameRect(7));
}

TEST(SpriteAnimationTest, FirstAdvanceStartsTheAuthoredClip)
{
    FHeroFixture hero;
    hero.animation->clip = "walk";
    hero.animation->advance(0.15f); // starts at 0, then 0.15s -> index 1
    EXPECT_EQ(hero.sprite->uvRect, hero.animation->frameRect(1));
    EXPECT_EQ(hero.animation->currentClip(), "walk");
}

TEST(SpriteAnimationTest, SystemAdvancesOnlyWhenThePolicyAllows)
{
    FHeroFixture hero;
    hero.animation->clip = "walk";
    bool bPlaying        = false;

    SpriteAnimationSystem system;
    system._sceneProvider = [&hero]() { return &hero.scene; };
    system._tickPolicy    = [&bPlaying]() { return bPlaying; };

    const glm::vec4 authored = hero.sprite->uvRect;
    system.onUpdate(0.25f);
    EXPECT_EQ(hero.sprite->uvRect, authored) << "an edited scene keeps its authored uvRect";

    bPlaying = true;
    system.onUpdate(0.0f); // starts the clip
    system.onUpdate(0.25f);
    EXPECT_EQ(hero.sprite->uvRect, hero.animation->frameRect(2));
}

TEST(SpriteAnimationTest, UnloadedAssetDoesNotAdvanceAndWarnsOnce)
{
    ensureReflectionReady();
    Scene   scene{"UnloadedAnimation"};
    Node*   node   = scene.createNode3D("Hero", scene.getRootNode());
    Entity* entity = node->getEntity();
    auto*   sprite = entity->addComponent<Sprite2DComponent>();
    auto*   animation = entity->addComponent<SpriteAnimationComponent>();
    animation->animation = SpriteAnimationSetRef("Content/Animations/__sprite_anim_unloaded.yaanim.json");
    animation->clip      = "walk";

    const glm::vec4 authored = sprite->uvRect;
    animation->advance(0.1f);
    animation->advance(0.1f);
    EXPECT_FALSE(animation->play("walk"));
    EXPECT_FALSE(animation->play("walk"));
    EXPECT_EQ(sprite->uvRect, authored);
    EXPECT_FALSE(animation->isPlaying());
}

TEST(SpriteAnimationTest, ReloadResolvesThePlayingClipByName)
{
    FHeroFixture hero;
    hero.animation->play("walk");
    hero.animation->advance(0.25f);
    EXPECT_EQ(hero.sprite->uvRect, hero.animation->frameRect(2));

    // Same slot, new document: walk moves from index 1 to the only clip, so
    // the cached index would read off the end.
    auto narrowed     = std::make_shared<SpriteAnimationSet>();
    narrowed->columns = 1;
    narrowed->rows    = 1;
    narrowed->clips   = {{.name = "walk", .frames = {0}, .fps = 10.0f, .bLoop = true}};
    auto* store = AssetTypeRegistry::get().store<SpriteAnimationSet>();
    store->registerAsset(kHeroAsset, narrowed);
    hero.animation->advance(0.0f);
    EXPECT_EQ(hero.animation->currentClip(), "walk");
    EXPECT_EQ(hero.sprite->uvRect, glm::vec4(0.0f, 0.0f, 1.0f, 1.0f));

    // invalidate drops the entry. The ref keeps the old slot until rebind;
    // the replacement is a different sheet and walk's frame is no longer 0.
    store->invalidate(kHeroAsset);
    auto shifted     = std::make_shared<SpriteAnimationSet>();
    shifted->columns = 2;
    shifted->rows    = 1;
    shifted->clips   = {{.name = "walk", .frames = {1}, .fps = 10.0f, .bLoop = true}};
    store->registerAsset(kHeroAsset, shifted);
    hero.animation->animation.rebind();
    hero.animation->advance(0.0f);
    EXPECT_EQ(hero.animation->currentClip(), "walk");
    EXPECT_EQ(hero.sprite->uvRect, glm::vec4(0.5f, 0.0f, 1.0f, 1.0f));
}

TEST(SpriteAnimationTest, EditResetsThePlayhead)
{
    FHeroFixture hero;
    hero.animation->clip = "walk";
    hero.animation->play("idle");
    EXPECT_EQ(hero.animation->currentClip(), "idle");

    hero.animation->onEdit();
    EXPECT_FALSE(hero.animation->isPlaying());
    EXPECT_TRUE(hero.animation->currentClip().empty());
    hero.animation->advance(0.15f);
    EXPECT_EQ(hero.animation->currentClip(), "walk");
}

TEST(SpriteAnimationTest, AuthoredFieldsRoundTripAndRuntimeStateDoesNot)
{
    FHeroFixture hero;
    hero.animation->clip = "idle";
    hero.animation->play("walk");

    SceneSerializer      serializer(&hero.scene);
    const nlohmann::json saved = serializer.serialize();
    const std::string    text  = saved.dump();
    EXPECT_NE(text.find("SpriteAnimationComponent"), std::string::npos);
    EXPECT_NE(text.find(kHeroAsset), std::string::npos);
    EXPECT_NE(text.find("\"clip\""), std::string::npos);
    EXPECT_EQ(text.find("\"columns\""), std::string::npos);
    EXPECT_EQ(text.find("\"clips\""), std::string::npos);
    EXPECT_EQ(text.find("\"swing\""), std::string::npos);
    EXPECT_EQ(text.find("_elapsed"), std::string::npos);
    EXPECT_EQ(text.find("_playingClip"), std::string::npos);
    EXPECT_EQ(text.find("_clipIndex"), std::string::npos);

    Scene loaded("Loaded");
    SceneSerializer loader(&loaded);
    loader.deserialize(saved);
    Node* node = loaded.findNodeByPath("/Hero");
    ASSERT_NE(node, nullptr);
    auto* copy = node->getEntity()->getComponent<SpriteAnimationComponent>();
    ASSERT_NE(copy, nullptr);
    EXPECT_EQ(copy->animation.getPath(), kHeroAsset);
    EXPECT_EQ(copy->animation._handle, hero.animation->animation._handle);
    EXPECT_EQ(copy->clip, "idle");
    EXPECT_FALSE(copy->isPlaying());
    EXPECT_TRUE(copy->currentClip().empty());
}

struct FCountingTextureResolver final : IAssetRefResolver
{
    AssetSlot<Texture> slot{};
    mutable int        acquires = 0;
    // Stable path<->id mapping so repeated setPath() of the same path reuses the id.
    FPathAssetRefResolver&                 shared;
    mutable std::map<std::string, AssetId> pathToId;
    mutable std::map<AssetId, std::string> idToPath;

    explicit FCountingTextureResolver(FPathAssetRefResolver& base) : shared(base)
    {
        slot.state      = EAssetSlotState::Failed;
        slot.generation = 3;
    }

    AssetSlotHandle acquire(type_index_t refType, const AssetId&) const override
    {
        if (refType == type_index_v<TextureRef>) {
            ++acquires;
            return AssetHandle<Texture>(&slot, [](const AssetSlot<Texture>*) {});
        }
        return {};
    }

    std::optional<std::string> pathForUuid(const AssetId& id) const override
    {
        // Delegates to the fixture's map so the animation document resolved
        // before this guard was installed keeps the same id and stays loaded.
        return shared.pathForUuid(id);
    }

    std::optional<AssetId> uuidForPath(const std::string& path) const override
    {
        return shared.uuidForPath(path);
    }
};

struct FResolverGuard
{
    const IAssetRefResolver* previous = nullptr;

    explicit FResolverGuard(const IAssetRefResolver* next)
        : previous(getAssetRefResolver())
    {
        setAssetRefResolver(next);
    }

    ~FResolverGuard() { setAssetRefResolver(previous); }
};

TEST(SpriteAnimationTest, EmptyAtlasLeavesTheSpriteImageAlone)
{
    FHeroFixture             hero;
    FCountingTextureResolver resolver(hero.pathResolver);
    FResolverGuard           guard(&resolver);
    hero.sprite->image.samplerConfig.filterMode = EFilter::Nearest;
    hero.sprite->image.textureRef.setPath(canonicalizeAssetPath("Content/Textures/skin.png"));
    const int afterSkin = resolver.acquires;

    EXPECT_TRUE(hero.animation->play("walk"));
    EXPECT_EQ(hero.sprite->uvRect, hero.animation->frameRect(0));
    hero.animation->advance(0.3f); // {0,1,2,1} at 10 fps lands on frame 1
    EXPECT_EQ(hero.sprite->image.textureRef.getPath(), canonicalizeAssetPath("Content/Textures/skin.png"));
    EXPECT_EQ(hero.sprite->image.samplerConfig.filterMode, EFilter::Nearest);
    EXPECT_EQ(hero.sprite->uvRect, hero.animation->frameRect(1));
    EXPECT_EQ(resolver.acquires, afterSkin);
}

TEST(SpriteAnimationTest, AtlasPathRebindsOnlyWhenPathOrGenerationChanges)
{
    FHeroFixture             hero;
    FCountingTextureResolver resolver(hero.pathResolver);
    FResolverGuard           guard(&resolver);
    hero.animation->animation.get()->atlas.setPath(canonicalizeAssetPath("Content/Textures/hero_walk.png"));
    hero.sprite->image.samplerConfig.filterMode  = EFilter::Nearest;
    hero.sprite->image.samplerConfig.addressMode = ESamplerAddressMode::ClampToEdge;

    hero.sprite->image.textureRef.setPath(canonicalizeAssetPath("Content/Textures/hero_walk.png"));
    const int afterMatch = resolver.acquires;
    EXPECT_TRUE(hero.animation->play("walk"));
    hero.animation->advance(0.25f);
    EXPECT_EQ(resolver.acquires, afterMatch);
    EXPECT_EQ(hero.sprite->image.samplerConfig.filterMode, EFilter::Nearest);
    EXPECT_EQ(hero.sprite->image.samplerConfig.addressMode, ESamplerAddressMode::ClampToEdge);

    hero.sprite->image.textureRef.setPath(canonicalizeAssetPath("Content/Textures/skin.png"));
    const int afterSkin = resolver.acquires;
    EXPECT_TRUE(hero.animation->play("idle"));
    EXPECT_EQ(hero.sprite->image.textureRef.getPath(), canonicalizeAssetPath("Content/Textures/hero_walk.png"));
    EXPECT_EQ(hero.sprite->uvRect, hero.animation->frameRect(1));
    EXPECT_EQ(hero.sprite->image.samplerConfig.filterMode, EFilter::Nearest);

    // Applying the atlas assigns the set's ref, so the image shares the very
    // slot the atlas already holds instead of acquiring the same path again.
    const SpriteAnimationSet* set = hero.animation->animation.get();
    ASSERT_NE(set, nullptr);
    EXPECT_EQ(hero.sprite->image.textureRef._handle.get(), set->atlas._handle.get());
    EXPECT_EQ(resolver.acquires, afterSkin);

    hero.animation->advance(0.2f);
    EXPECT_EQ(resolver.acquires, afterSkin);

    // A new generation on the shared slot is visible through the same handle;
    // nothing re-acquires.
    resolver.slot.generation += 1;
    hero.animation->advance(0.2f);
    EXPECT_EQ(hero.sprite->image.textureRef.getPath(), canonicalizeAssetPath("Content/Textures/hero_walk.png"));
    EXPECT_EQ(hero.sprite->image.samplerConfig.filterMode, EFilter::Nearest);
    EXPECT_EQ(resolver.acquires, afterSkin);
}

TEST(SpriteAnimationTest, EditAppliesTheInitialFrame)
{
    FHeroFixture hero;
    hero.animation->animation.get()->atlas.setPath(canonicalizeAssetPath("Content/Textures/hero_walk.png"));
    hero.animation->clip                    = "walk";
    hero.sprite->image.textureRef.setPath(canonicalizeAssetPath("Content/Textures/skin.png"));
    hero.sprite->image.samplerConfig.filterMode = EFilter::Nearest;
    EXPECT_TRUE(hero.animation->play("idle"));

    hero.animation->onEdit();
    EXPECT_FALSE(hero.animation->isPlaying());
    EXPECT_TRUE(hero.animation->currentClip().empty());
    EXPECT_EQ(hero.sprite->image.textureRef.getPath(), canonicalizeAssetPath("Content/Textures/hero_walk.png"));
    EXPECT_EQ(hero.sprite->image.samplerConfig.filterMode, EFilter::Nearest);
    EXPECT_EQ(hero.sprite->uvRect, hero.animation->frameRect(0));
}

TEST(SpriteAnimationTest, LoadAppliesTheInitialFrameAndKeepsSampler)
{
    FHeroFixture hero;
    hero.animation->animation.get()->atlas.setPath(canonicalizeAssetPath("Content/Textures/hero_walk.png"));
    hero.animation->clip                    = "idle";
    hero.sprite->image.textureRef.setPath(canonicalizeAssetPath("Content/Textures/skin.png"));
    hero.sprite->image.samplerConfig.filterMode  = EFilter::Nearest;
    hero.sprite->image.samplerConfig.addressMode = ESamplerAddressMode::ClampToEdge;
    hero.sprite->uvRect                          = glm::vec4(0.1f, 0.2f, 0.3f, 0.4f);

    SceneSerializer      serializer(&hero.scene);
    const nlohmann::json saved = serializer.serialize();

    Scene           loaded("LoadedAtlas");
    SceneSerializer loader(&loaded);
    loader.deserialize(saved);
    Node* node = loaded.findNodeByPath("/Hero");
    ASSERT_NE(node, nullptr);
    auto* sprite    = node->getEntity()->getComponent<Sprite2DComponent>();
    auto* animation = node->getEntity()->getComponent<SpriteAnimationComponent>();
    ASSERT_NE(sprite, nullptr);
    ASSERT_NE(animation, nullptr);
    EXPECT_EQ(sprite->image.textureRef.getPath(), canonicalizeAssetPath("Content/Textures/hero_walk.png"));
    EXPECT_EQ(sprite->image.samplerConfig.filterMode, EFilter::Nearest);
    EXPECT_EQ(sprite->image.samplerConfig.addressMode, ESamplerAddressMode::ClampToEdge);
    EXPECT_EQ(sprite->uvRect, animation->frameRect(1));
    EXPECT_FALSE(animation->isPlaying());
}

TEST(SpriteAnimationTest, SpriteArrivingAfterAnimationStillShowsTheInitialFrame)
{
    FPathAssetRefResolver pathResolver;
    FResolverGuard        guard(&pathResolver);
    ensureReflectionReady();
    constexpr const char* kAsset = "sprite-anim-late-sprite";
    auto                  set    = makeHeroSet();
    set->atlas.setPath(canonicalizeAssetPath("Content/Textures/hero_walk.png"));
    AssetTypeRegistry::get().store<SpriteAnimationSet>()->registerAsset(kAsset, set);

    Scene   scene{"LateSprite"};
    Entity* entity    = scene.createNode3D("Hero", scene.getRootNode())->getEntity();
    auto*   animation = entity->addComponent<SpriteAnimationComponent>();
    animation->animation = SpriteAnimationSetRef(kAsset);
    animation->clip      = "idle";
    animation->onPostSerialize();

    auto* sprite = entity->addComponent<Sprite2DComponent>();
    sprite->image.textureRef.setPath(canonicalizeAssetPath("Content/Textures/skin.png"));
    sprite->image.samplerConfig.filterMode = EFilter::Nearest;
    sprite->onPostSerialize();
    EXPECT_EQ(sprite->image.textureRef.getPath(), canonicalizeAssetPath("Content/Textures/hero_walk.png"));
    EXPECT_EQ(sprite->image.samplerConfig.filterMode, EFilter::Nearest);
    EXPECT_EQ(sprite->uvRect, animation->frameRect(1));
}

TEST(SpriteAnimationTest, HotReloadAppliesTheInitialFrameWithoutAdvancing)
{
    FHeroFixture hero;
    hero.animation->clip                    = "idle";
    hero.animation->animation.get()->atlas.setPath(canonicalizeAssetPath("Content/Textures/hero_walk.png"));
    hero.sprite->image.samplerConfig.filterMode = EFilter::Nearest;
    hero.animation->onEdit();
    EXPECT_EQ(hero.sprite->image.textureRef.getPath(), canonicalizeAssetPath("Content/Textures/hero_walk.png"));

    auto revised     = makeHeroSet();
    revised->atlas.setPath(canonicalizeAssetPath("Content/Textures/other_sheet.png"));
    revised->clips   = {{.name = "idle", .frames = {2}, .fps = 1.0f, .bLoop = true}};
    AssetTypeRegistry::get().store<SpriteAnimationSet>()->registerAsset(kHeroAsset, revised);

    bool                  bPlaying = false;
    SpriteAnimationSystem system;
    system._sceneProvider = [&hero]() { return &hero.scene; };
    system._tickPolicy    = [&bPlaying]() { return bPlaying; };
    system.onUpdate(1.0f);
    EXPECT_FALSE(hero.animation->isPlaying());
    EXPECT_TRUE(hero.animation->currentClip().empty());
    EXPECT_EQ(hero.sprite->image.textureRef.getPath(), canonicalizeAssetPath("Content/Textures/other_sheet.png"));
    EXPECT_EQ(hero.sprite->uvRect, hero.animation->frameRect(2));
    EXPECT_EQ(hero.sprite->image.samplerConfig.filterMode, EFilter::Nearest);
}

struct SpriteSheetFields
{
    std::string          path;
    std::array<double, 4> uv{};
};

std::map<uint64_t, SpriteSheetFields> animatedSpriteFields(const nlohmann::json& sceneJson)
{
    std::map<uint64_t, SpriteSheetFields> fields;
    for (const auto& entityJson : sceneJson.at("entities")) {
        const auto& components = entityJson.at("components");
        if (!components.contains("SpriteAnimationComponent") || !components.contains("Sprite2DComponent")) {
            continue;
        }
        const auto& image = components.at("Sprite2DComponent").at("image");
        const auto& uv    = components.at("Sprite2DComponent").at("uvRect");
        SpriteSheetFields entry;
        entry.path = image.at("textureRef").at("hint").get<std::string>();
        for (int index = 0; index < 4; ++index) {
            entry.uv[static_cast<size_t>(index)] = uv.at(index).get<double>();
        }
        fields.emplace(entityJson.at("id").get<uint64_t>(), std::move(entry));
    }
    return fields;
}

// Mounts the example Content root so Content/ animation documents resolve,
// then checks that a load already showing the atlas frame does not rewrite
// the derived image path or uvRect on save.
TEST(SpriteAnimationTest, ExampleScenesRoundTripKeepsDerivedSpriteFields)
{
    if (!VirtualFileSystem::get()) {
        VirtualFileSystem::init();
    }
    VirtualFileSystem* vfs = VirtualFileSystem::get();
    const auto contentRoot = std::filesystem::current_path() / "Example/2DRpgPrototype/Content";
    vfs->mount("ProjectContent", contentRoot);
    struct UnmountContent
    {
        VirtualFileSystem* vfs = nullptr;
        ~UnmountContent()
        {
            if (vfs) {
                vfs->unmount("ProjectContent");
            }
        }
    } unmount{vfs};
    AssetTypeRegistry::get().store<SpriteAnimationSet>()->clear();

    test::FPathIdTestResolver resolver;
    test::FPathIdTestScope    refScope(&resolver);
    const auto seedAnimationRefs = [&resolver](const nlohmann::json& document) {
        const auto visit = [&](const auto& self, const nlohmann::json& node) -> void {
            if (!node.is_object()) {
                if (node.is_array()) {
                    for (const auto& child : node) {
                        self(self, child);
                    }
                }
                return;
            }
            const auto animation = node.find("animation");
            if (animation != node.end() && animation->is_object()) {
                const auto uuid = animation->find("uuid");
                const auto hint = animation->find("hint");
                if (uuid != animation->end() && uuid->is_string() && hint != animation->end() && hint->is_string()) {
                    AssetId id;
                    std::string error;
                    if (AssetId::parse(uuid->get<std::string>(), id, error)) {
                        resolver.idToPath[id] = canonicalizeAssetPath(hint->get<std::string>());
                    }
                }
            }
            for (const auto& [key, child] : node.items()) {
                (void)key;
                self(self, child);
            }
        };
        visit(visit, document);
    };

    const char* paths[] = {
        "ProjectContent://Scenes/Town.scene.json",
        "ProjectContent://Scenes/House.scene.json",
        "ProjectContent://Scenes/TownLarge.scene.json",
    };
    const std::filesystem::path roundTripPath =
        std::filesystem::temp_directory_path() / ("ya-scene-roundtrip-" + AssetId::generate().toString() + ".json");
    for (const char* path : paths) {
        std::ifstream input(vfs->translatePath(path), std::ios::binary);
        ASSERT_TRUE(input.is_open()) << path;
        std::ostringstream beforeStream;
        beforeStream << input.rdbuf();
        const nlohmann::json sceneDocument = nlohmann::json::parse(beforeStream.str());
        seedAnimationRefs(sceneDocument);
        const auto beforeFields = animatedSpriteFields(sceneDocument);
        ASSERT_FALSE(beforeFields.empty()) << path;

        Scene           scene{"RoundTrip"};
        SceneSerializer serializer(&scene);
        ASSERT_TRUE(serializer.loadFromFile(path)) << path;

        auto view = scene.getRegistry().view<SpriteAnimationComponent, Sprite2DComponent>();
        std::size_t animatedCount = 0;
        for (auto entity : view) {
            ++animatedCount;
            auto& animation = view.get<SpriteAnimationComponent>(entity);
            auto& sprite    = view.get<Sprite2DComponent>(entity);
            const SpriteAnimationSet* set = animation.animation.get();
            ASSERT_NE(set, nullptr) << path;
            ASSERT_TRUE(set->atlas.hasPath()) << path;
            EXPECT_EQ(sprite.image.textureRef.getPath(), set->atlas.getPath()) << path;
            EXPECT_EQ(sprite.image.samplerConfig.filterMode, EFilter::Nearest) << path;
            const SpriteAnimationClip* authored = set->findClip(animation.clip);
            ASSERT_NE(authored, nullptr) << animation.clip;
            ASSERT_FALSE(authored->frames.empty());
            const glm::vec4 expected = set->frameRect(authored->frames.front());
            EXPECT_NEAR(sprite.uvRect.x, expected.x, 1e-4f) << path;
            EXPECT_NEAR(sprite.uvRect.y, expected.y, 1e-4f) << path;
            EXPECT_NEAR(sprite.uvRect.z, expected.z, 1e-4f) << path;
            EXPECT_NEAR(sprite.uvRect.w, expected.w, 1e-4f) << path;
            EXPECT_FALSE(animation.isPlaying());
        }
        EXPECT_EQ(animatedCount, beforeFields.size()) << path;

        ASSERT_TRUE(serializer.saveToFile(roundTripPath.string()));
        std::ifstream saved(roundTripPath, std::ios::binary);
        ASSERT_TRUE(saved.is_open());
        std::ostringstream afterStream;
        afterStream << saved.rdbuf();
        const auto afterFields = animatedSpriteFields(nlohmann::json::parse(afterStream.str()));
        ASSERT_EQ(afterFields.size(), beforeFields.size()) << path;
        for (const auto& [id, before] : beforeFields) {
            const auto found = afterFields.find(id);
            ASSERT_NE(found, afterFields.end()) << id;
            EXPECT_EQ(found->second.path, before.path) << path << " entity " << id;
            for (int index = 0; index < 4; ++index) {
                EXPECT_NEAR(found->second.uv[static_cast<size_t>(index)],
                            before.uv[static_cast<size_t>(index)],
                            1e-6)
                    << path << " entity " << id;
            }
        }
    }
    std::error_code removeError;
    std::filesystem::remove(roundTripPath, removeError);
}

TEST(SpriteAnimationTest, TwoEntitiesShareOneAssetSlot)
{
    FHeroFixture first;
    FHeroFixture second;
    ASSERT_NE(first.animation->animation._handle, nullptr);
    EXPECT_EQ(first.animation->animation._handle, second.animation->animation._handle);
    EXPECT_EQ(first.animation->animation.get(), second.animation->animation.get());
}

} // namespace ya
