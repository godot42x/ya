#include <gtest/gtest.h>

#if YA_HAVE_GL_BACKEND

    #include "GLDescriptorSet.h"

namespace ya
{

namespace
{

DescriptorSetLayoutBinding block(uint32_t binding, uint32_t count)
{
    return {.binding         = binding,
            .descriptorType  = EPipelineDescriptorType::UniformBuffer,
            .descriptorCount = count,
            .stageFlags      = EShaderStage::Vertex};
}

} // namespace

// The flat array is the layout's declaration order, not the binding numbers: a bake that sorted
// by binding would put binding 2's elements before binding 6's and every draw would install the
// wrong buffer at its point.
TEST(GLFlatBindingBaseTest, BasesFollowDeclarationOrderNotBindingNumbers)
{
    DescriptorSetLayoutDesc layout;
    layout.bindings = {block(6, 1), block(2, 3), block(9, 1)};

    EXPECT_EQ(glFlatBindingBase(layout, 6), 0u);
    EXPECT_EQ(glFlatBindingBase(layout, 2), 1u);
    EXPECT_EQ(glFlatBindingBase(layout, 9), 4u);
}

TEST(GLFlatBindingBaseTest, AnUndeclaredBindingHasNoRange)
{
    DescriptorSetLayoutDesc layout;
    layout.bindings = {block(0, 2)};

    EXPECT_EQ(glFlatBindingBase(layout, 0), 0u);
    EXPECT_EQ(glFlatBindingBase(layout, 1), kAbsentBinding);
    EXPECT_EQ(glFlatBindingBase(layout, 7), kAbsentBinding);
}

} // namespace ya

#endif
