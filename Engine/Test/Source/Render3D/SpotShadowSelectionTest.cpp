#include "Render3D/Shadow/Common/PointShadowSelection.h"

#include <gtest/gtest.h>

namespace ya
{
namespace
{

PointShadowCandidate spot(uint32_t index, uint32_t key, bool casts = true)
{
    return PointShadowCandidate{.lightInstanceIndex = index, .stableKey = key, .bCastsShadow = casts, .kind = 1u};
}

PointShadowCandidate omni(uint32_t index, uint32_t key, bool casts = true)
{
    return PointShadowCandidate{.lightInstanceIndex = index, .stableKey = key, .bCastsShadow = casts, .kind = 0u};
}

TEST(SpotShadowSelectionTest, OnlyAuthoredSpotCastersAreSelected)
{
    const PointShadowCandidate candidates[] = {
        omni(0, 1),
        spot(1, 2, false),
        spot(2, 3),
    };

    const SpotShadowSelection selection = selectShadowedLights<MAX_SPOT_LIGHT_SHADOWS>(candidates, MAX_SPOT_LIGHT_SHADOWS, 1u);

    ASSERT_EQ(selection.count, 1u);
    EXPECT_EQ(selection.lightInstanceIndices[0], 2u);
}

TEST(SpotShadowSelectionTest, TheSceneKeyDecidesTheOrderNotTheCandidateOrder)
{
    const PointShadowCandidate candidates[] = {spot(5, 9), spot(3, 4), spot(4, 7)};

    const SpotShadowSelection selection = selectShadowedLights<MAX_SPOT_LIGHT_SHADOWS>(candidates, MAX_SPOT_LIGHT_SHADOWS, 1u);

    ASSERT_EQ(selection.count, 3u);
    EXPECT_EQ(selection.lightInstanceIndices[0], 3u);
    EXPECT_EQ(selection.lightInstanceIndices[1], 4u);
    EXPECT_EQ(selection.lightInstanceIndices[2], 5u);
}

TEST(SpotShadowSelectionTest, TheBudgetCapsTheSelection)
{
    const PointShadowCandidate candidates[] = {spot(0, 0), spot(1, 1), spot(2, 2), spot(3, 3), spot(4, 4)};

    const SpotShadowSelection selection = selectShadowedLights<MAX_SPOT_LIGHT_SHADOWS>(candidates, 2u, 1u);

    ASSERT_EQ(selection.count, 2u);
    EXPECT_TRUE(selection.contains(0u));
    EXPECT_TRUE(selection.contains(1u));
    EXPECT_FALSE(selection.contains(2u));
}

TEST(SpotShadowSelectionTest, ASpotBudgetIsSeparateFromTheCubeBudget)
{
    const PointShadowCandidate candidates[] = {omni(0, 1), omni(1, 2), spot(2, 3)};

    const SpotShadowSelection spots = selectShadowedLights<MAX_SPOT_LIGHT_SHADOWS>(candidates, MAX_SPOT_LIGHT_SHADOWS, 1u);
    const PointShadowSelection cubes = selectShadowedLights<MAX_POINT_LIGHTS>(candidates, 1u, 0u);

    ASSERT_EQ(spots.count, 1u);
    ASSERT_EQ(cubes.count, 1u);
    EXPECT_EQ(spots.lightInstanceIndices[0], 2u);
    EXPECT_EQ(cubes.lightInstanceIndices[0], 0u);
}

} // namespace
} // namespace ya
