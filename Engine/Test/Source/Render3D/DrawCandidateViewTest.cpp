#include "Render3D/ViewRenderData.h"

#include <gtest/gtest.h>

#include <type_traits>
#include <vector>

namespace ya
{

TEST(DrawCandidateViewTest, ExposesImmutableContiguousSnapshot)
{
    std::vector<RenderDrawItem> candidates(2);
    candidates[0].materialIndex = 7;
    candidates[1].materialIndex = 11;

    const DrawCandidateView view{std::span<const RenderDrawItem>(candidates)};

    EXPECT_FALSE(view.empty());
    EXPECT_EQ(view.size(), 2u);
    EXPECT_EQ(view[0].materialIndex, 7u);
    EXPECT_EQ(view[1].materialIndex, 11u);
    EXPECT_EQ(view.data(), candidates.data());
}

TEST(DrawCandidateViewTest, EmptyViewHasNoCandidates)
{
    const DrawCandidateView view{};

    EXPECT_TRUE(view.empty());
    EXPECT_EQ(view.size(), 0u);
    EXPECT_EQ(view.begin(), view.end());
    EXPECT_EQ(view.data(), nullptr);
}

TEST(DrawCandidateViewTest, IndexedViewReordersWithoutCopyingCandidates)
{
    std::vector<RenderDrawItem> candidates(3);
    candidates[0].entityId = 10;
    candidates[1].entityId = 20;
    candidates[2].entityId = 30;
    const std::vector<uint32_t> order{2, 0, 1};

    const DrawCandidateView view{std::span<const RenderDrawItem>(candidates),
                                 std::span<const uint32_t>(order)};

    EXPECT_EQ(view.size(), 3u);
    EXPECT_EQ(view[0].entityId, 30u);
    EXPECT_EQ(view[1].entityId, 10u);
    EXPECT_EQ(view[2].entityId, 20u);
    EXPECT_EQ(view.data(), nullptr);

    uint32_t index = 0;
    for (const auto& item : view) {
        EXPECT_EQ(item.entityId, candidates[order[index]].entityId);
        ++index;
    }
    EXPECT_EQ(index, order.size());
}

TEST(DrawCandidateViewTest, DrawPacketCarriesGroupingContractWithoutOwningCandidates)
{
    std::vector<RenderDrawItem> candidates(2);
    candidates[0].materialIndex = 13;
    candidates[1].materialIndex = 13;

    DrawPacket packet{
        .candidates    = DrawCandidateView{std::span<const RenderDrawItem>(candidates)},
        .materialIndex = 13,
        .firstInstance = 4,
        .instanceCount = 2,
        .sortKey       = 2.5f,
        .bSkinned      = true,
    };

    EXPECT_FALSE(packet.isValid());
    EXPECT_EQ(packet.candidates.size(), 2u);
    EXPECT_EQ(packet.materialIndex, 13u);
    EXPECT_EQ(packet.firstInstance, 4u);
    EXPECT_EQ(packet.instanceCount, 2u);
    EXPECT_FLOAT_EQ(packet.sortKey, 2.5f);
    EXPECT_TRUE(packet.bSkinned);
}

TEST(DrawCandidateViewTest, DrawPacketGroupingPreservesSortedOrder)
{
    auto* meshA = reinterpret_cast<Mesh*>(static_cast<uintptr_t>(1));
    auto* meshB = reinterpret_cast<Mesh*>(static_cast<uintptr_t>(2));
    auto* matA  = reinterpret_cast<Material*>(static_cast<uintptr_t>(3));
    auto* matB  = reinterpret_cast<Material*>(static_cast<uintptr_t>(4));

    std::vector<RenderDrawItem> candidates(4);
    candidates[0] = RenderDrawItem{.mesh = meshA, .material = matA, .materialIndex = 1, .sortKey = 1.0f};
    candidates[1] = RenderDrawItem{.mesh = meshA, .material = matA, .materialIndex = 1, .sortKey = 2.0f};
    candidates[2] = RenderDrawItem{.mesh = meshB, .material = matB, .materialIndex = 2, .sortKey = 3.0f};
    candidates[3] = RenderDrawItem{.mesh = meshA, .material = matA, .materialIndex = 1, .sortKey = 4.0f};

    const auto packets = buildDrawPackets(
        DrawCandidateView{std::span<const RenderDrawItem>(candidates)},
        false);

    ASSERT_EQ(packets.size(), 3u);
    EXPECT_EQ(packets[0].candidates.size(), 2u);
    EXPECT_EQ(packets[0].firstInstance, 0u);
    EXPECT_EQ(packets[0].instanceCount, 2u);
    EXPECT_EQ(packets[0].mesh, meshA);
    EXPECT_EQ(packets[1].candidates.size(), 1u);
    EXPECT_EQ(packets[1].firstInstance, 2u);
    EXPECT_EQ(packets[1].mesh, meshB);
    EXPECT_EQ(packets[2].candidates.size(), 1u);
    EXPECT_EQ(packets[2].firstInstance, 3u);
    EXPECT_EQ(packets[2].mesh, meshA);
    EXPECT_FALSE(packets[0].bSkinned);
}

TEST(DrawCandidateViewTest, DrawBucketSplitsOpaqueAndTransparentRanges)
{
    std::vector<RenderDrawItem> candidates(3);
    candidates[0].entityId = 10;
    candidates[1].entityId = 20;
    candidates[2].entityId = 30;
    const std::vector<uint32_t> order{2, 0, 1};

    ViewDrawBucket bucket;
    bucket.source      = &candidates;
    bucket.order       = order;
    bucket.opaqueCount = 2;

    EXPECT_EQ(bucket.size(), 3u);
    EXPECT_EQ(bucket.opaqueView().size(), 2u);
    EXPECT_EQ(bucket.transparentView().size(), 1u);
    EXPECT_EQ(bucket.opaqueView()[0].entityId, 30u);
    EXPECT_EQ(bucket.opaqueView()[1].entityId, 10u);
    EXPECT_EQ(bucket.transparentView()[0].entityId, 20u);
}

TEST(DrawCandidateViewTest, DrawBucketClearResetsTheSplit)
{
    ViewDrawBucket bucket;
    bucket.opaqueCount = 4;

    bucket.clear();

    EXPECT_EQ(bucket.opaqueCount, 0u);
    EXPECT_TRUE(bucket.empty());
    EXPECT_TRUE(bucket.opaqueView().empty());
    EXPECT_TRUE(bucket.transparentView().empty());
}

static_assert(std::is_same_v<decltype(std::declval<DrawCandidateView>()[0]),
                             const RenderDrawItem&>);

} // namespace ya
