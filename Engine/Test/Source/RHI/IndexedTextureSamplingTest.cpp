// The indexed-texture profile is one fact: capacity, encoding and the budget
// that bounds them. These cases pin the selection rule the sprite pipelines use
// at construction, without a device: a non-uniform device takes the largest
// legal table; a device without the feature takes the generated literal switch;
// other descriptors consume the same budget before the table does.

#include "RHI/IndexedTextureSampling.h"

#include <gtest/gtest.h>

namespace ya
{
namespace
{

using indexed_texture::Capabilities;
using indexed_texture::Profile;
using indexed_texture::Usage;

Capabilities generousDevice()
{
    return Capabilities{
        .nonUniformSupported   = true,
        .nonUniformEnabled     = true,
        .maxStageSamplers      = 1024,
        .maxStageSampledImages = 1024,
        .maxStageResources     = 1024,
        .maxSetSamplers        = 4096,
        .maxSetSampledImages   = 4096,
        .maxCombinedSamplers   = 4096,
    };
}

TEST(IndexedTextureSamplingTest, NonUniformDeviceSelectsTheLargestNativeProfile)
{
    const auto layout = indexed_texture::selectTableLayout(generousDevice());
    ASSERT_TRUE(layout.profile.has_value());
    EXPECT_EQ(*layout.profile, Profile::Native64);
    EXPECT_EQ(layout.capacity, 64u);
}

TEST(IndexedTextureSamplingTest, SupportedButNotEnabledFallsBackToTheLiteralSwitch)
{
    Capabilities capabilities = generousDevice();
    capabilities.nonUniformEnabled = false; // the feature exists but the device did not enable it
    const auto layout = indexed_texture::selectTableLayout(capabilities);
    ASSERT_TRUE(layout.profile.has_value());
    EXPECT_EQ(*layout.profile, Profile::Literal16);
    EXPECT_EQ(layout.capacity, 16u);
}

TEST(IndexedTextureSamplingTest, OtherDescriptorsAreReservedBeforeChoosingTheTable)
{
    Capabilities capabilities = generousDevice();
    capabilities.maxStageSamplers = 32;
    const Usage usage{.stageSamplers = 8};
    const auto layout = indexed_texture::selectTableLayout(capabilities, usage);
    ASSERT_TRUE(layout.profile.has_value());
    // 64 + 8 > 32, 16 + 8 <= 32.
    EXPECT_EQ(*layout.profile, Profile::Native16);
    EXPECT_EQ(layout.capacity, 16u);
}

TEST(IndexedTextureSamplingTest, ADeviceThatCannotAffordOneSlotNamesThat)
{
    Capabilities capabilities = generousDevice();
    capabilities.maxStageSamplers = 0;
    const auto layout = indexed_texture::selectTableLayout(capabilities);
    EXPECT_FALSE(layout.profile.has_value());
    EXPECT_FALSE(static_cast<bool>(layout));
    EXPECT_EQ(layout.capacity, 0u);
}

TEST(IndexedTextureSamplingTest, TheTableIsTheOneGeneratedFromTheProfileConfig)
{
    ASSERT_EQ(indexed_texture::kProfiles.size(), 4u);
    EXPECT_EQ(indexed_texture::info(Profile::Native64).capacity, 64u);
    EXPECT_TRUE(indexed_texture::info(Profile::Native64).nonUniform);
    EXPECT_EQ(indexed_texture::info(Profile::Literal16).capacity, 16u);
    EXPECT_FALSE(indexed_texture::info(Profile::Literal16).nonUniform);
    EXPECT_EQ(indexed_texture::info(Profile::Literal1).capacity, 1u);
    EXPECT_EQ(indexed_texture::kProfileDefine, "YA_INDEXED_TEXTURE_PROFILE");
}

} // namespace
} // namespace ya
