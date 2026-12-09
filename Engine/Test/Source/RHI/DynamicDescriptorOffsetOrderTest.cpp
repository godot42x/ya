#include "GLDescriptorSet.h"

#include <gtest/gtest.h>

#include <vector>

namespace ya
{
namespace
{

using ya::GLDynamicBinding;

TEST(DynamicDescriptorOffsetOrderTest, OffsetsFollowSetThenBindingThenElement)
{
    // The list a caller passes is positional; this is the order it is defined by. Declared out of
    // order on purpose: a helper that trusted the declaration order would bind set 1's offset to
    // set 0's binding and still look plausible on screen.
    const std::vector<GLDynamicBinding> bindings = {
        {.set = 1, .binding = 0, .element = 0},
        {.set = 0, .binding = 3, .element = 0},
        {.set = 0, .binding = 1, .element = 0},
    };

    const std::vector<uint32_t> ordinals = glDynamicOffsetOrdinals(bindings);

    ASSERT_EQ(ordinals.size(), 3u);
    EXPECT_EQ(ordinals[0], 2u) << "set 1 sorts after every set 0 binding";
    EXPECT_EQ(ordinals[1], 1u) << "binding 3 of set 0 takes the second offset";
    EXPECT_EQ(ordinals[2], 0u) << "binding 1 of set 0 takes the first";
}

TEST(DynamicDescriptorOffsetOrderTest, ElementsOfOneBindingAreConsecutive)
{
    // An array binding contributes one offset per element, and they stay together.
    const std::vector<GLDynamicBinding> bindings = {
        {.set = 0, .binding = 2, .element = 1},
        {.set = 0, .binding = 2, .element = 0},
        {.set = 0, .binding = 5, .element = 0},
    };

    const std::vector<uint32_t> ordinals = glDynamicOffsetOrdinals(bindings);

    ASSERT_EQ(ordinals.size(), 3u);
    EXPECT_EQ(ordinals[0], 1u) << "element 1 of binding 2 is the second offset";
    EXPECT_EQ(ordinals[1], 0u) << "element 0 of binding 2 is the first";
    EXPECT_EQ(ordinals[2], 2u) << "binding 5 follows both elements of binding 2";
}

TEST(DynamicDescriptorOffsetOrderTest, AnEmptyBindGetsAnEmptyMap)
{
    EXPECT_TRUE(glDynamicOffsetOrdinals({}).empty());
}

} // namespace

} // namespace ya
