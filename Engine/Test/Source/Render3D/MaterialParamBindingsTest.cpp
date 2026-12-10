// The pipeline cache's namespace is folded from the pipeline-shape facts C++
// declares. These tests pin the fold: a change to a binding's descriptor type has
// to change the value, because a blob written under the old shape must never be
// read under the new one. A red test here means the namespace moved -- update the
// pinned value, and expect the next launch to start cold.

#include "Render3D/Common/MaterialParamBindings.h"

#include <gtest/gtest.h>

namespace
{
using namespace ya;

TEST(MaterialParamBindingsTest, TheFoldIsPinned)
{
    // {schema, (0, UniformBufferDynamic, 1, Fragment), (0, UniformBufferDynamic, 1, Vertex|Fragment)}
    // folded with FNV-1a-64.
    EXPECT_EQ(materialParamBindingFingerprint(), 0xdde43c0e9e00dd45ull);
}

TEST(MaterialParamBindingsTest, TheMaterialParamBindingIsDynamic)
{
    // The arena + per-draw offset path (MaterialDescPool) cannot work on a static
    // binding: every draw would read the buffer's first slot instead of its own.
    EXPECT_EQ(kMaterialParamBindingFragment.descriptorType, EPipelineDescriptorType::UniformBufferDynamic);
    EXPECT_EQ(kMaterialParamBindingVertexFragment.descriptorType, EPipelineDescriptorType::UniformBufferDynamic);
}

TEST(MaterialParamBindingsTest, TheFoldReadsItsInputs)
{
    // A fold that quietly stopped reading what it is given would still return a
    // number, and the namespace would stop tracking the declarations.
    constexpr uint64_t seed = 14695981039346656037ull;
    EXPECT_NE(materialParamBindingFingerprint(), seed);
    EXPECT_NE(foldPipelineShapeField(seed, 0), foldPipelineShapeField(seed, 1));
}

} // namespace
