#include "Core/Async/TaskQueue.h"
#include "Core/Common/AssetRef.h"
#include "Core/Common/TextureSlot.h"
#include "Core/System/VirtualFileSystem.h"
#include "RHI/Core/Image.h"
#include "RHI/Core/Texture.h"
#include "RHI/Render.h"
#include "Resource/AssetManager.h"
#include "Resource/Core/Meta/AssetRegistry.h"

#include <gtest/gtest.h>

#include <chrono>
#include <thread>
#include <unordered_map>

namespace ya
{
namespace
{

// Enough of a backend for AssetManager to accept load requests. Decoding a
// missing file fails before any upload, so none of these are ever called.
struct NullRender final : IRender
{
    void                           destroy() override {}
    void                           setShaderStorage(std::shared_ptr<ShaderStorage>) override {}
    std::shared_ptr<ShaderStorage> getShaderStorage() override { return {}; }
    void allocateCommandBuffers(uint32_t, std::vector<std::shared_ptr<CommandBuffer>>&) override {}
    void waitIdle() override {}
    CommandBuffer*       beginIsolateCommands(const std::string&) override { return nullptr; }
    void                  endIsolateCommands(CommandBuffer*) override {}
    IDescriptorSetHelper* getDescriptorHelper() override { return nullptr; }
    void  submitToQueue(const std::vector<void*>&, const std::vector<void*>&, const std::vector<void*>&, void*) override {}
    void* createSemaphore(const char*) override { return nullptr; }
    void  destroySemaphore(void*) override {}
};

struct NullImage final : IImage
{
    ImageHandle     getHandle() const override { return {}; }
    uint32_t        getWidth() const override { return 4; }
    uint32_t        getHeight() const override { return 4; }
    EFormat::T      getFormat() const override { return EFormat::R8G8B8A8_UNORM; }
    uint32_t        getMipLevels() const override { return 1; }
    uint32_t        getArrayLayers() const override { return 1; }
    EImageUsage::T  getUsage() const override { return EImageUsage::Sampled; }
    EImageLayout::T getCompatibilityLayout() const override { return EImageLayout::ShaderReadOnlyOptimal; }
    void            setDebugName(const std::string&) override {}
};

struct NullImageView final : IImageView
{
    ImageViewHandle getHandle() const override { return {}; }
    void            setDebugName(const std::string&) override {}
};

std::shared_ptr<Texture> makeCpuOnlyTexture(const std::string& label)
{
    return Texture::from(wrapImageResource(std::make_shared<NullImage>(), std::make_shared<NullImageView>(), label));
}

// Paths that never exist, so every async decode fails on the worker.
constexpr const char* kMissingA = "Content/Textures/__slot_test_missing_a.png";
constexpr const char* kMissingB = "Content/Textures/__slot_test_missing_b.png";

class TextureAssetSlotTest : public ::testing::Test
{
  protected:
    struct TestResolver final : IAssetRefResolver
    {
        std::unordered_map<std::string, AssetId> pathToId;
        std::unordered_map<std::string, std::string> idToPath;

        AssetSlotHandle acquire(type_index_t refType, const AssetId& id) const override
        {
            if (refType != type_index_v<TextureRef>) {
                return {};
            }
            const auto pathIt = idToPath.find(id.toString());
            if (pathIt == idToPath.end()) {
                return {};
            }
            AssetManager::TextureLoadRequest request;
            request.filepath   = pathIt->second;
            request.sourcePath = pathIt->second;
            request.assetId    = id;
            return AssetManager::get()->loadTexture(request);
        }

        std::optional<std::string> pathForUuid(const AssetId& id) const override
        {
            const auto it = idToPath.find(id.toString());
            return it == idToPath.end() ? std::nullopt : std::optional<std::string>(it->second);
        }

        std::optional<AssetId> uuidForPath(const std::string& path) const override
        {
            const auto it = pathToId.find(canonicalizeAssetPath(path));
            return it == pathToId.end() ? std::nullopt : std::optional<AssetId>(it->second);
        }
    };

    NullRender render;
    TestResolver resolver;
    const IAssetRefResolver* previousResolver = nullptr;

    void SetUp() override
    {
        previousResolver = getAssetRefResolver();
        for (const char* path : {kMissingA, kMissingB}) {
            const AssetId id = AssetId::generate();
            resolver.pathToId.emplace(canonicalizeAssetPath(path), id);
            resolver.idToPath.emplace(id.toString(), canonicalizeAssetPath(path));
        }
        setAssetRefResolver(&resolver);
        // Loading resolves meta through the VFS, which hosts mount first.
        if (!VirtualFileSystem::get()) {
            VirtualFileSystem::init();
        }
        // Completion callbacks run inline; an App from an earlier test may
        // have left its frame sink installed. clearCache (not clearTextures)
        // also drops model/tileset entries earlier suites may have left in
        // the shared AssetManager.
        AssetManager::setFrameTaskSink({});
        AssetManager::get()->clearCache();
        AssetManager::get()->setRender(&render);
        TaskQueue::get().start(1);
    }

    void TearDown() override
    {
        AssetManager::get()->clearCache();
        AssetManager::get()->setRender(nullptr);
        setAssetRefResolver(previousResolver);
    }

    static bool pumpUntilUpdated(const AssetHandle<Texture>& handle)
    {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (handle->state == EAssetSlotState::Loading) {
            if (std::chrono::steady_clock::now() > deadline) {
                return false;
            }
            TaskQueue::get().processMainThreadCallbacks();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return true;
    }
};

TEST_F(TextureAssetSlotTest, SamePathSharesOneSlotAndCopiesShareIt)
{
    TextureRef first(kMissingA);
    TextureRef second;
    second.setPath(kMissingA);
    TextureRef copy = first;
    TextureRef other(kMissingB);

    ASSERT_NE(first._handle, nullptr);
    EXPECT_EQ(first._handle, second._handle);
    EXPECT_EQ(first._handle, copy._handle);
    EXPECT_NE(first._handle, other._handle);
    EXPECT_EQ(first.getResolveState(), EAssetResolveState::Loading);
}

TEST_F(TextureAssetSlotTest, MissingFileTurnsEverySharingRefFailed)
{
    TextureRef first(kMissingA);
    TextureRef copy = first;
    bool       bNotified = false;
    AssetManager::get()->loadTexture(AssetManager::TextureLoadRequest{
        .filepath = kMissingA,
        .onReady  = [&](const std::shared_ptr<Texture>& texture) {
            EXPECT_EQ(texture, nullptr);
            bNotified = true;
        },
    });

    ASSERT_TRUE(pumpUntilUpdated(first._handle));
    // The slot state is published before the completion callback runs; wait
    // for the callback rather than assuming it won the race with the pump.
    const auto notifyDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!bNotified && std::chrono::steady_clock::now() < notifyDeadline) {
        TaskQueue::get().processMainThreadCallbacks();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    EXPECT_EQ(first.getResolveState(), EAssetResolveState::Failed);
    EXPECT_EQ(copy.getResolveState(), EAssetResolveState::Failed);
    EXPECT_EQ(first.get(), nullptr);
    EXPECT_EQ(first._handle->generation, 1u);
    EXPECT_TRUE(bNotified);
    EXPECT_TRUE(AssetManager::get()->isTextureLoadFailed(kMissingA));

    // A failed slot stays failed for new requests instead of re-decoding.
    TextureRef later(kMissingA);
    EXPECT_EQ(later._handle, first._handle);
    EXPECT_EQ(later.getResolveState(), EAssetResolveState::Failed);
}

TEST_F(TextureAssetSlotTest, PathOperationsReachUuidEntriesAcrossVariants)
{
    const AssetId id = AssetId::generate();
    auto          loadVariant = [&](const std::string& settingsHash, AssetManager::ETextureColorSpace colorSpace)
    {
        AssetManager::TextureLoadRequest request;
        request.filepath              = kMissingA;
        request.sourcePath            = kMissingA;
        request.assetId               = id;
        request.effectiveSettingsHash = settingsHash;
        request.colorSpace            = colorSpace;
        return AssetManager::get()->loadTexture(request);
    };

    AssetHandle<Texture> first  = loadVariant("settings-a", AssetManager::ETextureColorSpace::SRGB);
    AssetHandle<Texture> second = loadVariant("settings-b", AssetManager::ETextureColorSpace::Linear);
    ASSERT_NE(first, nullptr);
    ASSERT_NE(second, nullptr);
    EXPECT_NE(first, second);

    EXPECT_TRUE(pumpUntilUpdated(first));
    EXPECT_TRUE(pumpUntilUpdated(second));
    EXPECT_TRUE(AssetManager::get()->isTextureLoadFailed(kMissingA));

    // Both variants share one source spelling but have distinct UUID keys.
    // Path invalidation must reach all of them, not reconstruct one key.
    const uint64_t firstGeneration = first->generation;
    AssetManager::get()->invalidate(kMissingA);
    EXPECT_TRUE(pumpUntilUpdated(first));
    EXPECT_GT(first->generation, firstGeneration);

    AssetManager::get()->unload(kMissingA);
    EXPECT_EQ(first->state, EAssetSlotState::Failed);
    EXPECT_EQ(second->state, EAssetSlotState::Failed);
    EXPECT_FALSE(AssetManager::get()->isTextureLoadFailed(kMissingA));
}

TEST_F(TextureAssetSlotTest, RuntimeAcquireHitsIdentityCacheBeforeDecode)
{
    const AssetId id = AssetId::generate();
    AssetRecord   record;
    record.uuid = id;
    record.type = "Texture";
    record.meta.type = "Texture";

    const std::string settingsHash = AssetManager::effectiveTextureSettingsHash(record.meta);
    AssetManager::TextureLoadRequest request;
    request.filepath              = kMissingA;
    request.sourcePath            = kMissingA;
    request.assetId               = id;
    request.effectiveSettingsHash = settingsHash;
    AssetHandle<Texture> cached    = AssetManager::get()->loadTexture(request);
    ASSERT_NE(cached, nullptr);
    ASSERT_TRUE(pumpUntilUpdated(cached));

    // The record names a different (also missing) source. A cache miss would
    // decode and fail; a hit must return the existing slot without touching it.
    std::string error;
    AssetSlotHandle acquired =
        AssetManager::get()->acquireTextureAsset(record, kMissingB, false, error);
    EXPECT_EQ(acquired.get(), static_cast<const AssetSlotBase*>(cached.get()));
    EXPECT_TRUE(error.empty());
}

TEST_F(TextureAssetSlotTest, RuntimeAcquireUsesAssetColorSpaceForCacheIdentity)
{
    const AssetId id = AssetId::generate();
    AssetRecord   record;
    record.uuid = id;
    record.type = "Texture";
    record.meta.type = "Texture";
    record.meta.settings = {{"colorSpace", "linear"}};

    const std::string settingsHash = AssetManager::effectiveTextureSettingsHash(record.meta);
    AssetManager::TextureLoadRequest request;
    request.filepath              = kMissingA;
    request.sourcePath            = kMissingA;
    request.assetId               = id;
    request.effectiveSettingsHash = settingsHash;
    request.colorSpace            = AssetManager::ETextureColorSpace::Linear;
    AssetHandle<Texture> cached    = AssetManager::get()->loadTexture(request);
    ASSERT_NE(cached, nullptr);
    ASSERT_TRUE(pumpUntilUpdated(cached));

    std::string error;
    AssetSlotHandle acquired =
        AssetManager::get()->acquireTextureAsset(record, kMissingB, false, error);
    EXPECT_EQ(acquired.get(), static_cast<const AssetSlotBase*>(cached.get()));
    EXPECT_TRUE(error.empty());
}

TEST_F(TextureAssetSlotTest, EffectiveSettingsHashOwnsColorSpaceAndDefaults)
{
    AssetMeta implicit;
    AssetMeta srgb;
    srgb.settings = {{"colorSpace", "srgb"}};
    AssetMeta linear;
    linear.settings = {{"colorSpace", "linear"}};
    AssetMeta preferredFormat;
    preferredFormat.settings = {{"preferredFormat", "r8"}};

    // Default and explicit SRGB describe the same effective settings; colorSpace
    // is part of the digest, not a second identity argument.
    EXPECT_EQ(AssetManager::effectiveTextureSettingsHash(implicit),
              AssetManager::effectiveTextureSettingsHash(srgb));
    EXPECT_NE(AssetManager::effectiveTextureSettingsHash(implicit),
              AssetManager::effectiveTextureSettingsHash(linear));
    EXPECT_NE(AssetManager::effectiveTextureSettingsHash(implicit),
              AssetManager::effectiveTextureSettingsHash(preferredFormat));
}

TEST_F(TextureAssetSlotTest, ReloadUpdatesTheSameSlot)
{
    TextureRef ref(kMissingA);
    ASSERT_TRUE(pumpUntilUpdated(ref._handle));
    const AssetHandle<Texture> slot = ref._handle;

    AssetManager::get()->invalidate(kMissingA);
    EXPECT_EQ(ref.getResolveState(), EAssetResolveState::Loading);
    ASSERT_TRUE(pumpUntilUpdated(ref._handle));

    EXPECT_EQ(ref._handle, slot);
    EXPECT_EQ(ref.getResolveState(), EAssetResolveState::Failed);
    EXPECT_EQ(slot->generation, 2u);
}

TEST_F(TextureAssetSlotTest, UnloadFailsHeldSlotAndNextRequestGetsANewOne)
{
    TextureRef ref(kMissingA);
    const AssetHandle<Texture> slot = ref._handle;

    AssetManager::get()->unload(kMissingA);
    EXPECT_EQ(ref.getResolveState(), EAssetResolveState::Failed);

    TextureRef fresh(kMissingA);
    EXPECT_NE(fresh._handle, slot);
    ASSERT_TRUE(pumpUntilUpdated(fresh._handle));
}

TEST_F(TextureAssetSlotTest, ClearFailsSlotsStillHeldByRefs)
{
    TextureRef ref(kMissingA);
    AssetManager::get()->clearTextures();
    EXPECT_EQ(ref.getResolveState(), EAssetResolveState::Failed);
    EXPECT_EQ(ref.get(), nullptr);

    // The decode submitted before the clear must not update the slot again.
    for (int i = 0; i < 50; ++i) {
        TaskQueue::get().processMainThreadCallbacks();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    EXPECT_EQ(ref._handle->generation, 1u);
}

TEST_F(TextureAssetSlotTest, CollectUnusedKeepsHeldSlotsAndDropsTheRest)
{
    TextureRef held(kMissingA);
    {
        TextureRef dropped(kMissingB);
        ASSERT_TRUE(pumpUntilUpdated(dropped._handle));
    }
    ASSERT_TRUE(pumpUntilUpdated(held._handle));

    EXPECT_EQ(AssetManager::get()->collectUnused(), 1u);
    EXPECT_TRUE(AssetManager::get()->isTextureLoadFailed(kMissingA));
    EXPECT_FALSE(AssetManager::get()->isTextureLoadFailed(kMissingB));
}

TEST_F(TextureAssetSlotTest, RegisteredTextureIsReadyByNameUntilUnused)
{
    AssetManager::get()->registerTexture("__slot_test_registered", makeCpuOnlyTexture("registered"));
    EXPECT_NE(AssetManager::get()->getTextureByName("__slot_test_registered"), nullptr);

    EXPECT_EQ(AssetManager::get()->collectUnused(), 1u);
    EXPECT_EQ(AssetManager::get()->getTextureByName("__slot_test_registered"), nullptr);
}

TEST_F(TextureAssetSlotTest, EmptyPathBindsNothing)
{
    TextureRef ref(kMissingA);
    ref.setPath("");
    EXPECT_EQ(ref._handle, nullptr);
    EXPECT_EQ(ref.getResolveState(), EAssetResolveState::Empty);

    TextureSlot slot;
    EXPECT_TRUE(slot.isReady());
    EXPECT_FALSE(slot.isEnabledEffective());
}

TEST_F(TextureAssetSlotTest, WithoutRenderBackendRefsReadFailedAndNothingIsCached)
{
    AssetManager::get()->setRender(nullptr);
    TextureRef first(kMissingA);
    TextureRef second(kMissingB);

    EXPECT_EQ(first.getResolveState(), EAssetResolveState::Failed);
    EXPECT_EQ(second.getResolveState(), EAssetResolveState::Failed);
    EXPECT_EQ(AssetManager::get()->getStats().textureCount, 0u);
    EXPECT_FALSE(AssetManager::get()->isTextureLoadFailed(kMissingA));
}

} // namespace
} // namespace ya
