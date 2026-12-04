#include "Render3D/Profile/RenderProfile.h"

#include <gtest/gtest.h>

#include <set>
#include <string>

namespace ya
{

namespace
{

/// The selection is process-wide, and every case here changes it. Restoring it keeps a suite that
/// runs later from inheriting whichever tier happened to run last.
class RenderProfileTest : public ::testing::Test
{
  protected:
    void SetUp() override { _previous = currentRenderTierName(); }
    void TearDown() override { EXPECT_TRUE(selectRenderTier(_previous)); }

  private:
    std::string _previous;
};

} // namespace

TEST_F(RenderProfileTest, EveryTierIsBakedInAndSelectableByItsName)
{
    ASSERT_GE(renderProfileCount(), 2u);
    std::set<std::string> names;
    for (size_t i = 0; i < renderProfileCount(); ++i) {
        const RenderProfile& profile = renderProfiles()[i];
        ASSERT_NE(profile.name, nullptr);
        EXPECT_TRUE(names.insert(profile.name).second) << "duplicate tier name: " << profile.name;
        EXPECT_TRUE(selectRenderTier(profile.name)) << "tier refused its own name: " << profile.name;
        EXPECT_EQ(currentRenderTierName(), profile.name);
    }
}

TEST_F(RenderProfileTest, AnUnknownTierIsRefusedAndKeepsTheCurrentSelection)
{
    ASSERT_TRUE(selectRenderTier("frontier"));
    const RenderProfile before = currentRenderProfile();
    EXPECT_FALSE(selectRenderTier("frontir"));
    EXPECT_EQ(currentRenderTierName(), "frontier");
    EXPECT_EQ(currentRenderProfile().tier, before.tier);
}

TEST_F(RenderProfileTest, ATierThatNeedsBaseVertexDrawIsRefusedWithoutIt)
{
    ASSERT_TRUE(selectRenderTier("frontier"));
    ASSERT_TRUE(currentRenderProfile().requiresBaseVertexDraw);
    EXPECT_FALSE(renderTierRefusal(/*bDeviceBaseVertexDraw=*/false).empty());
    EXPECT_TRUE(renderTierRefusal(/*bDeviceBaseVertexDraw=*/true).empty());
}

TEST_F(RenderProfileTest, ThePortableTierRunsWithoutBaseVertexDraw)
{
    ASSERT_TRUE(selectRenderTier("compatible"));
    EXPECT_FALSE(currentRenderProfile().requiresBaseVertexDraw);
    EXPECT_TRUE(renderTierRefusal(/*bDeviceBaseVertexDraw=*/false).empty());
}

/// The mapping is the whole point of the tier: a tier that needs base-vertex draws must ask the
/// batcher for batch-local indices, and the portable one must not -- otherwise both tiers buy the
/// same encoding and the switch is cosmetic.
TEST_F(RenderProfileTest, EachTierAsksTheBatcherForItsOwnIndexEncoding)
{
    ASSERT_TRUE(selectRenderTier("frontier"));
    EXPECT_EQ(currentRenderProfile().screenIndexStrategy(), EScreenIndexStrategy::DeviceDefault);
    ASSERT_TRUE(selectRenderTier("compatible"));
    EXPECT_EQ(currentRenderProfile().screenIndexStrategy(), EScreenIndexStrategy::FoldBaseIntoIndices);
}

/// The tier names the pipeline it runs, so "which pass set does this tier get" is a table
/// question rather than a branch somewhere. Control: the two rows must not name the same one.
TEST_F(RenderProfileTest, EachTierNamesItsPipeline)
{
    ASSERT_TRUE(selectRenderTier("frontier"));
    EXPECT_EQ(currentRenderProfile().pipeline, ERenderPipelineKind::Deferred);
    ASSERT_TRUE(selectRenderTier("compatible"));
    EXPECT_EQ(currentRenderProfile().pipeline, ERenderPipelineKind::Forward);
}

/// The device half of the same question: deferred needs compute lists and SSBOs, forward needs
/// neither, and naming a tier is not a promise the device has to keep.
TEST_F(RenderProfileTest, ADeviceWithoutComputeOrSsboCannotRunTheDeferredTier)
{
    ASSERT_TRUE(selectRenderTier("frontier"));
    EXPECT_TRUE(currentRenderProfile().deviceCanRunPipeline(/*bComputeShader=*/true, /*bStorageBuffer=*/true));
    EXPECT_FALSE(currentRenderProfile().deviceCanRunPipeline(/*bComputeShader=*/false, /*bStorageBuffer=*/true));
    EXPECT_FALSE(currentRenderProfile().deviceCanRunPipeline(/*bComputeShader=*/false, /*bStorageBuffer=*/false));

    ASSERT_TRUE(selectRenderTier("compatible"));
    EXPECT_TRUE(currentRenderProfile().deviceCanRunPipeline(/*bComputeShader=*/false, /*bStorageBuffer=*/false));
}

/// Control: the two strategies really do write different indices. If this ever fails, the mapping
/// above is decorative and the tier switch changes nothing.
TEST_F(RenderProfileTest, TheTwoEncodingsProduceDifferentIndexBuffers)
{
    const ScreenBatchIndexBase deviceLocal = screenBatchIndexBase(/*vertexBase=*/6, /*bDeviceBaseVertexDraw=*/true);
    const ScreenBatchIndexBase folded      = screenBatchIndexBase(/*vertexBase=*/6, /*bDeviceBaseVertexDraw=*/false);
    EXPECT_EQ(deviceLocal.rebase(0), 0u);
    EXPECT_EQ(folded.rebase(0), 6u);
    EXPECT_EQ(deviceLocal.drawBaseVertex(), 6);
    EXPECT_EQ(folded.drawBaseVertex(), 0);
}

} // namespace ya