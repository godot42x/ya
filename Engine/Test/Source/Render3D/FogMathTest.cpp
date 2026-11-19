#include "Render3D/Common/FogSettings.h"
#include "Render3D/ScreenSpace/FogStage.h"

#include <glm/gtc/matrix_transform.hpp>

#include <gtest/gtest.h>

#include <cmath>

namespace ya
{
namespace
{

/// The curve the shader evaluates, pinned where it is decided.
///
/// Three pairs, not one: the interesting failures are "linear instead of
/// exponential" and "start distance ignored", and either slips through a single
/// sample.
TEST(FogMath, AmountMatchesTheDocumentedCurve)
{
    // span = 5 m, tau = 0.05 -> 1 - exp(-0.0025)
    EXPECT_NEAR(fogAmount(10.0f, 0.01f, 5.0f), 0.00249688f, 1e-6f);
    // span = 45 m, tau = 0.45 -> 1 - exp(-0.2025)
    EXPECT_NEAR(fogAmount(50.0f, 0.01f, 5.0f), 0.18331349f, 1e-6f);
    // span = 95 m, tau = 4.75 -> 1 - exp(-22.5625), i.e. saturated
    EXPECT_NEAR(fogAmount(100.0f, 0.05f, 5.0f), 0.99999999f, 1e-6f);
}

TEST(FogMath, NothingCloserThanTheStartDistance)
{
    EXPECT_EQ(fogAmount(0.0f, 0.05f, 5.0f), 0.0f);
    EXPECT_EQ(fogAmount(5.0f, 0.05f, 5.0f), 0.0f);
    EXPECT_EQ(fogAmount(4.9f, 0.05f, 5.0f), 0.0f) << "inside the start distance is not negative fog";
    EXPECT_GT(fogAmount(5.1f, 0.05f, 5.0f), 0.0f);
}

TEST(FogMath, DensityIsMonotonicAtAFixedDistance)
{
    const float light = fogAmount(80.0f, 0.01f, 5.0f);
    const float heavy = fogAmount(80.0f, 0.05f, 5.0f);
    EXPECT_LT(light, heavy);
    EXPECT_GT(heavy, 0.5f) << "a dense fog has to be visible at 80 m, or the effect is not there";
    EXPECT_LT(light, 0.5f);
}

TEST(FogMath, SettingsAreOffByDefaultAndZeroDensityMeansNoWork)
{
    const FogSettings defaults;
    EXPECT_FALSE(defaults.bEnabled) << "off by default: the effect must not move any baseline";
    EXPECT_FALSE(defaults.isActive());

    FogSettings zeroDensity = defaults;
    zeroDensity.bEnabled   = true;
    zeroDensity.density    = 0.0f;
    EXPECT_FALSE(zeroDensity.isActive()) << "a pass that provably cannot change a pixel is not appended";

    FogSettings enabled = zeroDensity;
    enabled.density     = 0.01f;
    EXPECT_TRUE(enabled.isActive());
}

TEST(FogMath, NonDistancesAreMissedRatherThanFogged)
{
    // The sky carries no depth: nothing to fog, and a NaN must not paint the frame.
    EXPECT_TRUE(fogMissesPixel(0.0f));
    EXPECT_TRUE(fogMissesPixel(-1.0f));
    EXPECT_TRUE(fogMissesPixel(std::nanf("")));
    EXPECT_FALSE(fogMissesPixel(12.0f));
}

/// Height is a multiplier on the density, and below the base the air is as thick
/// as the distance term says: that is what makes "falloff 0" the same effect as
/// F-01 instead of a different one that happens to look similar.
TEST(FogMath, HeightFactorIsOneAtOrBelowTheBaseHeight)
{
    for (float height : {-50.0f, -1.0f, 0.0f, 2.0f}) {
        EXPECT_EQ(fogHeightFactor(height, 0.4f, 2.0f), 1.0f) << "height " << height;
    }
    EXPECT_NEAR(fogHeightFactor(2.0f + 1.0f / 0.4f, 0.4f, 2.0f), 0.36787945f, 1e-6f) << "one e-fold up";
}

TEST(FogMath, HeightFactorFallsMonotonicallyWithAltitude)
{
    const float falloff = 0.4f;
    const float base    = 0.0f;
    float       previous = fogHeightFactor(0.0f, falloff, base);
    for (float height = 0.5f; height <= 20.0f; height += 0.5f) {
        const float current = fogHeightFactor(height, falloff, base);
        EXPECT_LT(current, previous) << "height " << height;
        previous = current;
    }
}

TEST(FogMath, AStrongerFalloffThinsTheAirAtEveryAltitude)
{
    for (float height : {1.0f, 3.0f, 10.0f}) {
        EXPECT_LT(fogHeightFactor(height, 0.8f, 0.0f), fogHeightFactor(height, 0.2f, 0.0f))
            << "height " << height;
    }
    // Zero falloff is exactly one, not an approximation of it: the F-01 image is
    // compared bit for bit against this configuration.
    for (float height : {-100.0f, 0.0f, 7.0f, 1000.0f}) {
        EXPECT_EQ(fogHeightFactor(height, 0.0f, 0.0f), 1.0f) << "height " << height;
    }
}

TEST(FogMath, RayFactorAveragesTheTwoEndsAndFallsWhenTheCameraRises)
{
    // Ray from a low camera: one end at base height, one end at 3 m.
    const float lowCamera  = fogRayHeightFactor(1.9f, 3.0f, 0.4f, 0.0f);
    const float highCamera = fogRayHeightFactor(3.0f, 3.0f, 0.4f, 0.0f);
    EXPECT_GT(lowCamera, highCamera) << "the same surface seen from higher is seen through thinner air";

    // The average is over the two ends, so a ray fully below the base is untouched.
    EXPECT_EQ(fogRayHeightFactor(-5.0f, -1.0f, 0.4f, 0.0f), 1.0f);
}

/// The settings struct is what the shader reads: nothing is recomputed or
/// renormalized between the two, so a value that reaches the stage reaches the
/// GPU unchanged.
TEST(FogMath, SettingsMapOntoTheShaderFrameData)
{
    FogStage stage;
    FogSettings settings;
    settings.bEnabled      = true;
    settings.color         = glm::vec3(0.25f, 0.5f, 0.75f);
    settings.density       = 0.02f;
    settings.startDistance = 7.5f;
    settings.heightFalloff = 0.3f;
    settings.baseHeight    = 1.25f;
    stage.setSettings(settings);

    RenderStageContext ctx{};
    ctx.viewExtent          = Extent2D{640, 480};
    ctx.camera.projection   = glm::perspectiveRH_ZO(glm::radians(60.0f), 640.0f / 480.0f, 0.1f, 1000.0f);

    const FogStage::FrameData data = stage.buildFrameData(ctx, true);
    EXPECT_EQ(data.screenResolution.x, 640);
    EXPECT_EQ(data.screenResolution.y, 480);
    EXPECT_FLOAT_EQ(data.density, 0.02f);
    EXPECT_FLOAT_EQ(data.startDistance, 7.5f);
    EXPECT_FLOAT_EQ(data.heightFalloff, 0.3f);
    EXPECT_FLOAT_EQ(data.baseHeight, 1.25f);
    EXPECT_FLOAT_EQ(data.fogColor.x, 0.25f);
    EXPECT_FLOAT_EQ(data.fogColor.y, 0.5f);
    EXPECT_FLOAT_EQ(data.fogColor.z, 0.75f);
    EXPECT_EQ(data.reverseY, 1u);
    EXPECT_FALSE(stage.buildFrameData(ctx, false).reverseY);

    // The inverse view is what turns a view-space position into a world height; a
    // wrong one silently puts the fog at the wrong altitude rather than failing.
    const glm::mat4 expectedView = glm::inverse(ctx.camera.view);
    for (int column = 0; column < 4; ++column) {
        for (int row = 0; row < 4; ++row) {
            EXPECT_NEAR(data.invViewMat[column][row], expectedView[column][row], 1e-5f);
        }
    }

    // The inverse projection is what turns depth back into a distance; a wrong
    // one silently changes the fog curve rather than failing.
    const glm::mat4 expected = glm::inverse(ctx.camera.projection);
    for (int column = 0; column < 4; ++column) {
        for (int row = 0; row < 4; ++row) {
            EXPECT_NEAR(data.invProjectMat[column][row], expected[column][row], 1e-5f);
        }
    }
}

/// A disabled stage appends nothing. The number is the assertion: "off" has to
/// mean no pass and no allocation, not a pass that copies its input through.
TEST(FogMath, DisabledStageAppendsNoPass)
{
    FogStage stage;
    EXPECT_EQ(stage.getAppendedPassCount(), 0u);
    stage.beginFrame();
    EXPECT_EQ(stage.getAppendedPassCount(), 0u);

    FogSettings settings;
    settings.bEnabled = false;
    stage.setSettings(settings);
    EXPECT_FALSE(stage.isEnabled());
}

} // namespace
} // namespace ya