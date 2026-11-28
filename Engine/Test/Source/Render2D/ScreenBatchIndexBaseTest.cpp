#include "Render2D/TextureTableBatch.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <vector>

namespace ya
{

namespace
{

TextureTableKey keyFor(int id)
{
    return TextureTableKey{.identity = reinterpret_cast<const void*>(static_cast<uintptr_t>(id))};
}

/// What the recorder's write step produces for one remap: the indices it copies
/// into the shared index buffer and the base vertex it names at the draw.
struct WrittenBatches
{
    std::vector<std::vector<uint32_t>> indices;
    std::vector<int32_t>               drawBases;
};

/// Mirrors ScreenDrawRecorder::record: the batch's vertex base is the vertex
/// cursor before its flush, and both the written indices and the draw base come
/// from one policy value.
WrittenBatches writeBatches(const ScreenDrawRemap& remap, bool bDeviceBaseVertexDraw)
{
    WrittenBatches written;
    uint32_t       batchStartVertex = 0;
    for (const ScreenDrawBatchRange& batch : remap.batches) {
        const ScreenBatchIndexBase indexBase = screenBatchIndexBase(batchStartVertex, bDeviceBaseVertexDraw);
        std::vector<uint32_t>      values(batch.indexCount);
        for (uint32_t i = 0; i < batch.indexCount; ++i) {
            values[i] = indexBase.rebase(remap.indices[batch.firstIndex + i]);
        }
        written.indices.push_back(std::move(values));
        written.drawBases.push_back(indexBase.drawBaseVertex());
        batchStartVertex += batch.vertexCount;
    }
    return written;
}

void addQuad(std::vector<uint32_t>& indices, std::vector<uint32_t>& slots, uint32_t slot)
{
    const uint32_t base = static_cast<uint32_t>(slots.size());
    slots.insert(slots.end(), 4, slot);
    indices.insert(indices.end(), {base, base + 1, base + 3, base, base + 3, base + 2});
}

/// Two quads with one texture each, cut into two batches by a 4-vertex capacity.
ScreenDrawRemap twoBatchRemap()
{
    std::vector<uint32_t> indices;
    std::vector<uint32_t> slots;
    addQuad(indices, slots, 1);
    addQuad(indices, slots, 1);
    const std::vector<TextureTableKey>                 keys{keyFor(0), keyFor(1)};
    const std::vector<ScreenDrawCommandSpan>           commands{ScreenDrawCommandSpan{
        .firstIndex = 0,
        .indexCount = static_cast<uint32_t>(indices.size()),
        .bClipped   = false,
    }};
    return planScreenDrawRemap(
        indices,
        static_cast<uint32_t>(slots.size()),
        [&](uint32_t vertex) { return slots[vertex]; },
        keys,
        keyFor(0),
        commands,
        4,
        12,
        TextureTableCursor::kDefaultCapacity);
}

} // namespace

TEST(ScreenBatchIndexBaseTest, DeviceWithoutBaseVertexDrawFoldsTheBaseIntoTheIndices)
{
    const ScreenBatchIndexBase indexBase = screenBatchIndexBase(5, false);
    EXPECT_EQ(indexBase.rebase(0), 5u);
    EXPECT_EQ(indexBase.rebase(2), 7u);
    EXPECT_EQ(indexBase.drawBaseVertex(), 0);
}

TEST(ScreenBatchIndexBaseTest, DeviceWithBaseVertexDrawKeepsTheIndicesBatchLocal)
{
    const ScreenBatchIndexBase indexBase = screenBatchIndexBase(5, true);
    EXPECT_EQ(indexBase.rebase(0), 0u);
    EXPECT_EQ(indexBase.rebase(2), 2u);
    EXPECT_EQ(indexBase.drawBaseVertex(), 5);
}

TEST(ScreenBatchIndexBaseTest, EachBatchCarriesOnlyItsOwnBase)
{
    const ScreenDrawRemap remap = twoBatchRemap();
    ASSERT_EQ(remap.batches.size(), 2u);
    ASSERT_EQ(remap.batches[0].vertexCount, 4u);
    ASSERT_EQ(remap.batches[1].vertexCount, 4u);

    const WrittenBatches rebased = writeBatches(remap, false);
    const WrittenBatches local   = writeBatches(remap, true);
    ASSERT_EQ(rebased.indices.size(), 2u);
    ASSERT_EQ(local.indices.size(), 2u);

    // First batch starts at zero, so its rebased copy is its local copy.
    for (size_t i = 0; i < local.indices[0].size(); ++i) {
        EXPECT_EQ(rebased.indices[0][i], local.indices[0][i]);
    }
    // The second batch carries its own base only: 4 plus its batch-local index.
    for (size_t i = 0; i < local.indices[1].size(); ++i) {
        EXPECT_EQ(rebased.indices[1][i], local.indices[1][i] + 4u);
    }
    EXPECT_EQ(rebased.drawBases, (std::vector<int32_t>{0, 0}));
    EXPECT_EQ(local.drawBases, (std::vector<int32_t>{0, 4}));
}

TEST(ScreenBatchIndexBaseTest, BothPathsReachTheSameVertices)
{
    const ScreenDrawRemap remap = twoBatchRemap();
    ASSERT_EQ(remap.batches.size(), 2u);

    const WrittenBatches rebased = writeBatches(remap, false);
    const WrittenBatches local   = writeBatches(remap, true);

    for (size_t batch = 0; batch < remap.batches.size(); ++batch) {
        for (size_t i = 0; i < rebased.indices[batch].size(); ++i) {
            const int64_t rebasedVertex = static_cast<int64_t>(rebased.indices[batch][i]);
            const int64_t namedVertex = static_cast<int64_t>(local.indices[batch][i]) + local.drawBases[batch];
            EXPECT_EQ(rebasedVertex, namedVertex);
            // And that vertex is the one the plan meant: batch start plus local.
            EXPECT_EQ(rebasedVertex, static_cast<int64_t>(remap.batches[batch].firstVertex + local.indices[batch][i]));
        }
    }
}

TEST(ScreenBatchIndexBaseTest, TheRecordersCursorIsThePlansBatchStart)
{
    // record() hands the policy its vertex cursor, so that cursor has to equal
    // the plan's batch start for the rebase to land on the right vertices.
    const ScreenDrawRemap remap = twoBatchRemap();
    uint32_t              cursor = 0;
    for (const ScreenDrawBatchRange& batch : remap.batches) {
        EXPECT_EQ(cursor, batch.firstVertex);
        cursor += batch.vertexCount;
    }
}

} // namespace ya
