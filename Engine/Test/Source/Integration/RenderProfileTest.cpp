#include "Render3D/Profile/RenderProfile.h"

#include <gtest/gtest.h>

#include <set>
#include <string>

namespace ya
{

/// Tiers are baked together: picking one is a run-time choice, so the table has to answer for every
/// name without a rebuild.
TEST(RenderProfileTest, EveryTierIsBakedInAndSelectableByItsName)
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

/// A typo must be a refusal, not a silent fall-through to the default row.
TEST(RenderProfileTest, AnUnknownTierIsRefusedAndKeepsTheCurrentSelection)
{
    ASSERT_TRUE(selectRenderTier("frontier"));
    const RenderProfile before = currentRenderProfile();
    EXPECT_FALSE(selectRenderTier("frontir"));
    EXPECT_EQ(currentRenderTierName(), "frontier");
    EXPECT_EQ(currentRenderProfile().tier, before.tier);
}

/// The batch ceiling is derived from the index width, not typed twice: a tier cannot claim more
/// vertices than its encoding can name.
TEST(RenderProfileTest, TheBatchCeilingFollowsTheIndexWidth)
{
    for (size_t i = 0; i < renderProfileCount(); ++i) {
        const RenderProfile& profile = renderProfiles()[i];
        if (profile.indexWidthBits >= 32) {
            EXPECT_EQ(profile.maxBatchVertices(), 0xFFFFFFFFu) << profile.name;
        }
        else {
            EXPECT_EQ(profile.maxBatchVertices(), (1u << profile.indexWidthBits) - 1u) << profile.name;
        }
        EXPECT_EQ(profile.maxBatchQuads(), profile.maxBatchVertices() / 4u) << profile.name;
    }
}

/// The encoding decides the width: a tier that rebases at the draw can keep 16-bit indices, one
/// that writes the base into the indices cannot.
TEST(RenderProfileTest, TheEncodingAgreesWithTheWidthItNeeds)
{
    for (size_t i = 0; i < renderProfileCount(); ++i) {
        const RenderProfile& profile = renderProfiles()[i];
        if (profile.indexEncoding == EIndexEncoding::Uniform32) {
            EXPECT_EQ(profile.indexWidthBits, 32) << profile.name << " writes 32-bit indices";
        }
    }
}

} // namespace ya