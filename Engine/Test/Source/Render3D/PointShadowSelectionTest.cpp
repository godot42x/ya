#include "Render3D/Shadow/Common/PointShadowSelection.h"

#include <gtest/gtest.h>

#include <array>
#include <vector>

namespace ya
{
namespace
{

PointShadowCandidate caster(uint32_t index, uint32_t key, bool bCasts = true)
{
    return PointShadowCandidate{.lightInstanceIndex = index, .stableKey = key, .bCastsShadow = bCasts};
}

TEST(PointShadowSelectionTest, ACasterIsSelectedAndANonCasterNeverIs)
{
    const std::array candidates{caster(0, 0, false), caster(1, 1, true), caster(2, 2, false)};
    const PointShadowSelection selection =
        selectShadowedPointLights(std::span<const PointShadowCandidate>(candidates), 4);

    ASSERT_EQ(selection.count, 1u);
    EXPECT_EQ(selection.lightInstanceIndices[0], 1u);
    EXPECT_TRUE(selection.contains(1));
    EXPECT_FALSE(selection.contains(0));
}

TEST(PointShadowSelectionTest, TheAnswerDoesNotDependOnTheCandidateOrder)
{
    const std::array inOrder{caster(0, 10), caster(1, 20), caster(2, 30)};
    const std::array reversed{caster(2, 30), caster(1, 20), caster(0, 10)};

    const PointShadowSelection expected =
        selectShadowedPointLights(std::span<const PointShadowCandidate>(inOrder), 2);
    const PointShadowSelection actual =
        selectShadowedPointLights(std::span<const PointShadowCandidate>(reversed), 2);

    ASSERT_EQ(actual.count, expected.count);
    for (uint32_t slot = 0; slot < actual.count; ++slot) {
        EXPECT_EQ(actual.lightInstanceIndices[slot], expected.lightInstanceIndices[slot]);
    }
    // The scene's key order decides, so the budget picks the two smallest keys.
    EXPECT_EQ(actual.lightInstanceIndices[0], 0u);
    EXPECT_EQ(actual.lightInstanceIndices[1], 1u);
}

TEST(PointShadowSelectionTest, TheBudgetCapsTheSelection)
{
    const std::array candidates{caster(0, 0), caster(1, 1), caster(2, 2)};

    const PointShadowSelection one =
        selectShadowedPointLights(std::span<const PointShadowCandidate>(candidates), 1);
    ASSERT_EQ(one.count, 1u);
    EXPECT_EQ(one.lightInstanceIndices[0], 0u);

    const PointShadowSelection zero =
        selectShadowedPointLights(std::span<const PointShadowCandidate>(candidates), 0);
    EXPECT_TRUE(zero.empty());
}

TEST(PointShadowSelectionTest, TurningACastFlagOffPromotesTheNextCaster)
{
    const std::array before{caster(0, 0), caster(1, 1)};
    EXPECT_EQ(selectShadowedPointLights(std::span<const PointShadowCandidate>(before), 1)
                  .lightInstanceIndices[0],
              0u);

    const std::array after{caster(0, 0, false), caster(1, 1)};
    const PointShadowSelection promoted =
        selectShadowedPointLights(std::span<const PointShadowCandidate>(after), 1);
    ASSERT_EQ(promoted.count, 1u);
    EXPECT_EQ(promoted.lightInstanceIndices[0], 1u);
}

} // namespace
} // namespace ya
