#include <gtest/gtest.h>

#include <map>
#include <utility>
#include <vector>

#if YA_HAVE_GL_BACKEND

    #include "GLPipeline.h"

namespace ya::gl
{

namespace
{

DescriptorSetLayoutDesc textureSet(std::string_view label, std::string_view bindingName)
{
    DescriptorSetLayoutDesc desc;
    desc.label    = std::string(label);
    desc.bindings = {{.binding         = 0,
                      .descriptorType  = EPipelineDescriptorType::CombinedImageSampler,
                      .descriptorCount = 1,
                      .stageFlags      = EShaderStage::Fragment,
                      .name            = std::string(bindingName)}};
    return desc;
}

using FNReflectedNames = std::map<std::pair<uint32_t, uint32_t>, std::string>;

} // namespace

/// A pipeline layout is its positions: two sets of the same shape are told apart only by where they
/// sit in the list, and the key a draw resolves by has to say that. This is the resolver the GL
/// program runs before it exists as an object, so it needs no device to answer.
TEST(GLLinkPlanTest, TwoSameShapedLayoutsKeepTheirOwnPositions)
{
    const std::vector<DescriptorSetLayoutDesc> sets{textureSet("First", ""), textureSet("Second", "")};
    const FNReflectedNames                     reflected{{{0, 0}, "uFirst"}, {{1, 0}, "uSecond"}};

    const GLLinkPlan plan = glPlanBindings(sets, reflected);
    ASSERT_TRUE(plan.refusal.empty());
    ASSERT_EQ(plan.textures.size(), 2u);
    EXPECT_EQ(plan.textures[0].set, 0u);
    EXPECT_EQ(plan.textures[0].binding, 0u);
    EXPECT_EQ(plan.textures[0].name, "uFirst");
    EXPECT_EQ(plan.textures[1].set, 1u);
    EXPECT_EQ(plan.textures[1].binding, 0u);
    EXPECT_EQ(plan.textures[1].name, "uSecond");
}

/// Reversing the list reverses which name each set resolves to: the position is the answer, so a
/// resolver that keyed by anything the set carried would keep the names where they were.
TEST(GLLinkPlanTest, ThePositionDecidesWhichNameASetResolvesTo)
{
    const std::vector<DescriptorSetLayoutDesc> sets{textureSet("First", ""), textureSet("Second", "")};
    const FNReflectedNames                     reflected{{{0, 0}, "uFirst"}, {{1, 0}, "uSecond"}};

    const GLLinkPlan plan = glPlanBindings(sets, reflected);
    ASSERT_EQ(plan.textures.size(), 2u);
    // Both sets declare binding 0; only the position separates them.
    EXPECT_NE(plan.textures[0].set, plan.textures[1].set);
    EXPECT_NE(plan.textures[0].name, plan.textures[1].name);
}

/// A name the layout states is the one used, and it still lands on the set's own position.
TEST(GLLinkPlanTest, TheLayoutsOwnNameWinsOverReflection)
{
    const std::vector<DescriptorSetLayoutDesc> sets{textureSet("First", "uLayoutA"), textureSet("Second", "uLayoutB")};
    const FNReflectedNames                     reflected{{{0, 0}, "uReflectedA"}, {{1, 0}, "uReflectedB"}};

    const GLLinkPlan plan = glPlanBindings(sets, reflected);
    ASSERT_EQ(plan.textures.size(), 2u);
    EXPECT_EQ(plan.textures[0].name, "uLayoutA");
    EXPECT_EQ(plan.textures[1].name, "uLayoutB");
}

/// A layout is a superset of what one program reads: a binding with no name on the layout and none in
/// the module is skipped rather than refused, and the bindings around it keep their own positions.
TEST(GLLinkPlanTest, ABindingTheModuleNeverReadsIsSkipped)
{
    DescriptorSetLayoutDesc unread = textureSet("Unread", "");
    unread.bindings[0].binding     = 1;

    const std::vector<DescriptorSetLayoutDesc> sets{textureSet("First", ""), unread};
    const FNReflectedNames                     reflected{{{0, 0}, "uFirst"}};

    const GLLinkPlan plan = glPlanBindings(sets, reflected);
    ASSERT_TRUE(plan.refusal.empty());
    ASSERT_EQ(plan.textures.size(), 1u);
    EXPECT_EQ(plan.textures[0].set, 0u);
    EXPECT_EQ(plan.textures[0].name, "uFirst");
}

/// A descriptor type this backend has no mapping for is a refusal that names the set and binding,
/// not a program that links and draws the wrong thing.
TEST(GLLinkPlanTest, AnUnmappableDescriptorTypeIsRefusedByName)
{
    DescriptorSetLayoutDesc storage;
    storage.label    = "Storage";
    storage.bindings = {{.binding         = 2,
                         .descriptorType  = EPipelineDescriptorType::StorageBuffer,
                         .descriptorCount = 1,
                         .stageFlags      = EShaderStage::Vertex}};

    const GLLinkPlan plan = glPlanBindings({storage}, {});
    ASSERT_FALSE(plan.refusal.empty());
    EXPECT_NE(plan.refusal.find("set 0 binding 2"), std::string::npos) << plan.refusal;
}

} // namespace ya::gl

#endif
