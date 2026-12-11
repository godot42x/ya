#include "Render3D/Common/PostProcessingState.h"

#include <gtest/gtest.h>

namespace ya
{
namespace
{

PostProcessingLookOptions aLookWithEveryFieldSet()
{
    PostProcessingLookOptions look;
    look.bToneMap       = false;
    look.bGamma         = false;
    look.exposure       = 2.5f;
    look.bBloom         = true;
    look.bloomThreshold = 0.4f;
    look.bloomStrength  = 1.6f;
    look.grayscale      = 2;
    look.kernel         = 3;
    look.bGrain         = true;
    look.bInversion     = true;
    return look;
}

} // namespace

TEST(PostProcessingLookTest, ApplyLookWritesEveryProjectedField)
{
    const PostProcessingLookOptions look = aLookWithEveryFieldSet();
    PostProcessingState             post;

    post.applyLook(look);

    EXPECT_FALSE(post.bEnableToneMapping);
    EXPECT_FALSE(post.bEnableGammaCorrection);
    EXPECT_FLOAT_EQ(post.exposure, 2.5f);
    EXPECT_TRUE(post.bEnableBloom);
    EXPECT_FLOAT_EQ(post.bloomThreshold, 0.4f);
    EXPECT_FLOAT_EQ(post.bloomStrength, 1.6f);
    EXPECT_EQ(post.grayscaleMode, PostProcessingState::EGrayscaleMode::Weighted);
    EXPECT_EQ(post.kernelMode, PostProcessingState::EKernelMode::EdgeDetection);
    EXPECT_TRUE(post.bEnableRandomGrain);
    EXPECT_TRUE(post.bEnableInversion);
}

TEST(PostProcessingLookTest, FieldsOutsideTheLookKeepTheirValue)
{
    PostProcessingState post;
    post.toneMappingCurve      = PostProcessingState::EToneMappingCurve::Uncharted2;
    post.gamma                 = 1.8f;
    post.randomGrainStrength   = 0.2f;
    post.kernelTexelOffset     = 0.01f;
    post.bloomSoftKnee         = 0.5f;
    post.bloomExtractIntensity = 2.0f;
    post.bloomBlurPasses       = 7;
    post.fxaaSubpixelQuality   = 0.25f;
    post.fxaaEdgeThreshold     = 0.3f;

    post.applyLook(PostProcessingLookOptions{});

    EXPECT_EQ(post.toneMappingCurve, PostProcessingState::EToneMappingCurve::Uncharted2);
    EXPECT_FLOAT_EQ(post.gamma, 1.8f);
    EXPECT_FLOAT_EQ(post.randomGrainStrength, 0.2f);
    EXPECT_FLOAT_EQ(post.kernelTexelOffset, 0.01f);
    EXPECT_FLOAT_EQ(post.bloomSoftKnee, 0.5f);
    EXPECT_FLOAT_EQ(post.bloomExtractIntensity, 2.0f);
    EXPECT_EQ(post.bloomBlurPasses, 7u);
    EXPECT_FLOAT_EQ(post.fxaaSubpixelQuality, 0.25f);
    EXPECT_FLOAT_EQ(post.fxaaEdgeThreshold, 0.3f);
}

TEST(PostProcessingLookTest, GrayscaleAndKernelClampToTheirLastMember)
{
    PostProcessingState post;

    PostProcessingLookOptions below;
    below.grayscale = -3;
    below.kernel    = -1;
    post.applyLook(below);
    EXPECT_EQ(post.grayscaleMode, PostProcessingState::EGrayscaleMode::None);
    EXPECT_EQ(post.kernelMode, PostProcessingState::EKernelMode::None);

    PostProcessingLookOptions above;
    above.grayscale = 9;
    above.kernel    = 9;
    post.applyLook(above);
    EXPECT_EQ(post.grayscaleMode, PostProcessingState::EGrayscaleMode::Weighted);
    EXPECT_EQ(post.kernelMode, PostProcessingState::EKernelMode::EdgeDetection);
}

TEST(PostProcessingLookTest, LookOptionsRoundTripsThroughApplyLook)
{
    const PostProcessingLookOptions look = aLookWithEveryFieldSet();
    PostProcessingState             source;
    source.applyLook(look);

    const PostProcessingLookOptions read = source.lookOptions();
    EXPECT_EQ(read.bToneMap, look.bToneMap);
    EXPECT_EQ(read.bGamma, look.bGamma);
    EXPECT_FLOAT_EQ(read.exposure, look.exposure);
    EXPECT_EQ(read.bBloom, look.bBloom);
    EXPECT_FLOAT_EQ(read.bloomThreshold, look.bloomThreshold);
    EXPECT_FLOAT_EQ(read.bloomStrength, look.bloomStrength);
    EXPECT_EQ(read.grayscale, look.grayscale);
    EXPECT_EQ(read.kernel, look.kernel);
    EXPECT_EQ(read.bGrain, look.bGrain);
    EXPECT_EQ(read.bInversion, look.bInversion);

    PostProcessingState rebuilt;
    rebuilt.applyLook(read);
    EXPECT_EQ(rebuilt.grayscaleMode, source.grayscaleMode);
    EXPECT_EQ(rebuilt.kernelMode, source.kernelMode);
    EXPECT_FLOAT_EQ(rebuilt.exposure, source.exposure);
    EXPECT_EQ(rebuilt.bEnableInversion, source.bEnableInversion);
}

} // namespace ya
