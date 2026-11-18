#include "Resource/AssetManager.h"
#include "Resource/Core/Meta/AssetDecoder.h"
#include "Resource/Core/Meta/AssetRegistry.h"

#include <gtest/gtest.h>

#include <atomic>
#include <memory>
#include <string>

using ya::AssetDecoderRegistry;
using ya::AssetId;
using ya::AssetManager;
using ya::AssetRecord;
using ya::AssetSlot;
using ya::AssetSlotHandle;
using ya::FAssetDecodeRequest;
using ya::type_index_v;

namespace
{

// A type with no importer and no Derived product falls through to its type
// decoder; that is the derived-subasset path (glTF mesh/material/prefab).
struct FDerivedFixture
{
    std::shared_ptr<std::atomic<int>> decodes = std::make_shared<std::atomic<int>>(0);
    std::string                       type    = "TestDerivedAsset_" + AssetId::generate().toString();

    FDerivedFixture()
    {
        auto counter = decodes;
        AssetDecoderRegistry::get().registerTypeDecoder(
            type,
            [counter](const FAssetDecodeRequest&)
            {
                ++*counter;
                return std::make_shared<AssetSlot<int>>();
            });
        AssetManager::get()->clearDerivedAssetSlots();
    }

    ~FDerivedFixture() { AssetManager::get()->clearDerivedAssetSlots(); }
};

AssetRecord makeRecord(const std::string& type)
{
    AssetRecord record;
    record.uuid      = AssetId::generate();
    record.type      = type;
    record.meta.type = type;
    return record;
}

AssetSlotHandle acquire(const AssetRecord& record, ya::type_index_t refType)
{
    std::string     error;
    AssetSlotHandle slot =
        AssetManager::get()->acquireDerivedAssetSlot(record, refType, "Content/DerivedTest", false, error);
    EXPECT_NE(slot, nullptr) << error;
    return slot;
}

} // namespace

TEST(AssetDerivedSlotTest, SameIdentitySharesOneSlotAndDecodesOnce)
{
    FDerivedFixture fixture;
    AssetRecord     record = makeRecord(fixture.type);

    AssetSlotHandle first  = acquire(record, type_index_v<int>);
    AssetSlotHandle second = acquire(record, type_index_v<int>);

    ASSERT_NE(first, nullptr);
    EXPECT_EQ(first, second);
    EXPECT_EQ(fixture.decodes->load(), 1);
}

TEST(AssetDerivedSlotTest, DifferentIdentityOrRefTypeDecodesSeparately)
{
    FDerivedFixture fixture;
    AssetRecord     record = makeRecord(fixture.type);
    AssetRecord     other  = makeRecord(fixture.type);

    (void)acquire(record, type_index_v<int>);
    (void)acquire(other, type_index_v<int>);
    (void)acquire(record, type_index_v<float>);

    EXPECT_EQ(fixture.decodes->load(), 3);
}

TEST(AssetDerivedSlotTest, SlotStaysCachedAfterRefsDropUntilCollectUnused)
{
    FDerivedFixture fixture;
    AssetRecord     record = makeRecord(fixture.type);

    std::weak_ptr<const ya::AssetSlotBase> weak;
    {
        AssetSlotHandle first = acquire(record, type_index_v<int>);
        ASSERT_NE(first, nullptr);
        weak = first;
    }

    // The manager holds the strong reference, so the slot is still cached.
    EXPECT_FALSE(weak.expired());
    EXPECT_EQ(acquire(record, type_index_v<int>), weak.lock());
    EXPECT_EQ(fixture.decodes->load(), 1);

    // Reference-count driven release: only the unreferenced entry goes.
    EXPECT_GE(AssetManager::get()->collectUnused(), 1u);
    EXPECT_TRUE(weak.expired());

    (void)acquire(record, type_index_v<int>);
    EXPECT_EQ(fixture.decodes->load(), 2);
}

TEST(AssetDerivedSlotTest, CollectUnusedKeepsSlotsHeldByRefs)
{
    FDerivedFixture fixture;
    AssetRecord     record = makeRecord(fixture.type);

    AssetSlotHandle held = acquire(record, type_index_v<int>);
    ASSERT_NE(held, nullptr);
    EXPECT_EQ(held.use_count(), 2); // manager + this handle

    EXPECT_EQ(AssetManager::get()->collectUnused(), 0u);
    EXPECT_EQ(acquire(record, type_index_v<int>), held);
    EXPECT_EQ(fixture.decodes->load(), 1);
}

TEST(AssetDerivedSlotTest, ClearForgetsEveryIdentity)
{
    FDerivedFixture fixture;
    AssetRecord     record = makeRecord(fixture.type);

    AssetSlotHandle handle = acquire(record, type_index_v<int>);
    ASSERT_NE(handle, nullptr);

    AssetManager::get()->clearDerivedAssetSlots();

    AssetSlotHandle afterClear = acquire(record, type_index_v<int>);
    ASSERT_NE(afterClear, nullptr);
    EXPECT_NE(handle, afterClear);
    EXPECT_EQ(fixture.decodes->load(), 2);
}

TEST(AssetDerivedSlotTest, StatsCountCachedIdentities)
{
    FDerivedFixture fixture;
    AssetRecord     record = makeRecord(fixture.type);
    (void)acquire(record, type_index_v<int>);

    EXPECT_EQ(AssetManager::get()->getStats().derivedSlotCount, 1u);
}
