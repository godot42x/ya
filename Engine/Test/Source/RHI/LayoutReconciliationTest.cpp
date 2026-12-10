// The declaration side meets the reflection side: a layout is written in C++, the
// bindings a shader reads come from SPIR-V, and this check is the only thing that
// makes them agree. Every case here mirrors a way the two drift apart.

#include "RHI/ShaderLayoutReconciliation.h"

#include <gtest/gtest.h>

namespace
{
using namespace ya;
using namespace ya::rhi;

DescriptorSetLayoutDesc layoutWith(std::string label, uint32_t binding, EPipelineDescriptorType::T type,
                                   uint32_t count = 1)
{
    return DescriptorSetLayoutDesc{
        .label    = std::move(label),
        .bindings = {{.binding = binding, .descriptorType = type, .descriptorCount = count, .stageFlags = EShaderStage::Fragment}},
    };
}

ShaderReflection::ShaderResources stageWithBlock(uint32_t set, uint32_t binding)
{
    ShaderReflection::ShaderResources stage{};
    stage.stage = EShaderStage::Fragment;
    stage.uniformBuffers.push_back(ShaderReflection::UniformBuffer{.name = "uMaterial", .set = set, .binding = binding, .size = 176});
    return stage;
}

ShaderReflection::ShaderResources stageWithImage(uint32_t set, uint32_t binding, uint32_t arraySize)
{
    ShaderReflection::ShaderResources stage{};
    stage.stage = EShaderStage::Fragment;
    stage.sampledImages.push_back(ShaderReflection::Resource{
        .name = "uTexture0", .binding = binding, .set = set, .type = ShaderReflection::DataType::Sampler2D, .arraySize = arraySize});
    return stage;
}

TEST(LayoutReconciliationTest, ADynamicUniformBufferSatisfiesAReflectedBlock)
{
    // The shader cannot say whether a block is addressed with a dynamic offset;
    // only the layout can, and either kind carries the block.
    const std::vector<DescriptorSetLayoutDesc> layouts = {layoutWith("param", 0, EPipelineDescriptorType::UniformBufferDynamic)};
    EXPECT_FALSE(reconcileDescriptorLayouts(layouts, {stageWithBlock(0, 0)}).has_value());
}

TEST(LayoutReconciliationTest, ABlockTheLayoutNeverDeclaresIsRefused)
{
    const std::vector<DescriptorSetLayoutDesc> layouts = {layoutWith("frame", 0, EPipelineDescriptorType::UniformBuffer)};
    const auto why                                    = reconcileDescriptorLayouts(layouts, {stageWithBlock(1, 0)});
    ASSERT_TRUE(why.has_value());
    EXPECT_NE(why->find("set 1 binding 0"), std::string::npos);
}

TEST(LayoutReconciliationTest, AnImageWhereTheShaderReadsABlockIsRefused)
{
    const std::vector<DescriptorSetLayoutDesc> layouts = {layoutWith("param", 0, EPipelineDescriptorType::CombinedImageSampler)};
    const auto why = reconcileDescriptorLayouts(layouts, {stageWithBlock(0, 0)});
    ASSERT_TRUE(why.has_value());
    EXPECT_NE(why->find("uniform block"), std::string::npos);
}

TEST(LayoutReconciliationTest, AnArrayLargerThanTheDeclaredCountIsRefused)
{
    const std::vector<DescriptorSetLayoutDesc> layouts = {layoutWith("textures", 1, EPipelineDescriptorType::CombinedImageSampler, 1)};
    const auto why = reconcileDescriptorLayouts(layouts, {stageWithImage(0, 1, 4)});
    ASSERT_TRUE(why.has_value());
    EXPECT_NE(why->find("indexes 4"), std::string::npos);
}

TEST(LayoutReconciliationTest, ALayoutMayDeclareMoreThanTheShaderReads)
{
    // Passes share a layout across shaders; the check must not forbid that.
    const std::vector<DescriptorSetLayoutDesc> layouts = {
        layoutWith("param", 0, EPipelineDescriptorType::UniformBufferDynamic),
        layoutWith("textures", 0, EPipelineDescriptorType::CombinedImageSampler, 2),
    };
    EXPECT_FALSE(reconcileDescriptorLayouts(layouts, {stageWithBlock(0, 0)}).has_value());
}

} // namespace
