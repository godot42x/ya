#include "Render3D/Material/MaterialDescPool.h"

#include <gtest/gtest.h>

namespace ya
{

/// The capacity decision is the pool's whole answer to "can this frame be drawn": execute has
/// nothing left to decide, so the rule is testable without a device.
TEST(MaterialDescPoolCapacityTest, KeepsThePoolWhenTheRequestFits)
{
    const FPoolCapacityDecision decision = planPoolCapacity(16, 16, 2048);
    EXPECT_FALSE(decision.bGrow);
    EXPECT_FALSE(decision.bRefused);
    EXPECT_EQ(decision.capacity, 16u);
    EXPECT_EQ(decision.required, 16u);
}

TEST(MaterialDescPoolCapacityTest, GrowsToTheNextPowerOfTwo)
{
    const FPoolCapacityDecision decision = planPoolCapacity(16, 17, 2048);
    EXPECT_TRUE(decision.bGrow);
    EXPECT_FALSE(decision.bRefused);
    EXPECT_EQ(decision.capacity, 32u);
    EXPECT_EQ(decision.required, 17u);
}

TEST(MaterialDescPoolCapacityTest, StartsFromZeroWithoutUnderflow)
{
    const FPoolCapacityDecision decision = planPoolCapacity(0, 3, 2048);
    EXPECT_TRUE(decision.bGrow);
    EXPECT_EQ(decision.capacity, 4u);
}

/// A request above the cap refuses and leaves the capacity alone: clamping would hand the caller
/// a pool that silently cannot hold the materials it is about to index.
TEST(MaterialDescPoolCapacityTest, RefusesAboveTheCapAndKeepsTheCapacity)
{
    const FPoolCapacityDecision decision = planPoolCapacity(16, 2049, 2048);
    EXPECT_TRUE(decision.bRefused);
    EXPECT_FALSE(decision.bGrow);
    EXPECT_EQ(decision.capacity, 16u);
    EXPECT_EQ(decision.required, 2049u);
}

TEST(MaterialDescPoolCapacityTest, NeverGrowsPastTheCap)
{
    const FPoolCapacityDecision decision = planPoolCapacity(1500, 1600, 2048);
    EXPECT_TRUE(decision.bGrow);
    EXPECT_FALSE(decision.bRefused);
    EXPECT_LE(decision.capacity, 2048u);
    EXPECT_GE(decision.capacity, 1600u);
}

} // namespace ya