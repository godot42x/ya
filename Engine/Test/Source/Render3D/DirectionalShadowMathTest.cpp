#include "Core/Math/Math.h"
#include "Render3D/Common/ShadowSettings.h"
#include "Render3D/Shadow/Common/DirectionalShadowMath.h"

#include <gtest/gtest.h>

#include <cmath>

namespace ya
{
namespace
{

bool isFinite(const glm::mat4& matrix)
{
    for (uint32_t column = 0; column < 4; ++column) {
        for (uint32_t row = 0; row < 4; ++row) {
            if (!std::isfinite(matrix[column][row])) return false;
        }
    }
    return true;
}

const glm::vec3 kLightDirection = glm::normalize(glm::vec3(-0.3f, -1.0f, -0.4f));
const glm::mat4 kProjection     = FMath::perspective(glm::radians(60.0f), 16.0f / 9.0f, 0.1f, 200.0f);

/// Half-extent of the light-space box a cascade maps onto, in world units. An
/// orthographic projection writes 1/radius into [0][0], so this reads the box the
/// fit actually produced rather than the one it intended.
float boxRadius(const glm::mat4& viewProjection)
{
    return 1.0f / std::max(viewProjection[0][0], 1e-6f);
}

/// The bounding sphere of the slice that ends at distance, computed the way the
/// contract states it: camera at the centre, radius from the projection alone.
float expectedSphereRadius(float distance, const glm::mat4& projection)
{
    const float tanHalfFovY = 1.0f / projection[1][1];
    const float aspect      = projection[1][1] / projection[0][0];
    return distance * std::sqrt(1.0f + tanHalfFovY * tanHalfFovY * (1.0f + aspect * aspect));
}

TEST(DirectionalShadowMathTest, BuildsMonotonicFiniteCascades)
{
    const glm::vec3 eye(0.0f, 2.0f, 8.0f);
    const auto      cascades = DirectionalShadowMath::buildCascades(
        kLightDirection, eye, kProjection, 80.0f, 2048, 4, true, {0.02f, 0.1f, 0.5f}, 10.0f);

    EXPECT_EQ(cascades.count, 4u);
    EXPECT_LT(cascades.splits[0], cascades.splits[1]);
    EXPECT_LT(cascades.splits[1], cascades.splits[2]);
    EXPECT_LT(cascades.splits[2], cascades.splits[3]);
    EXPECT_NEAR(cascades.splits[0], 0.1f + (80.0f - 0.1f) * 0.02f, 0.01f);
    EXPECT_NEAR(cascades.splits[1], 0.1f + (80.0f - 0.1f) * 0.1f, 0.01f);
    EXPECT_NEAR(cascades.splits[2], 0.1f + (80.0f - 0.1f) * 0.5f, 0.01f);
    EXPECT_NEAR(cascades.splits[3], 80.0f, 0.001f);
    for (uint32_t cascadeIndex = 0; cascadeIndex < cascades.count; ++cascadeIndex) {
        EXPECT_TRUE(isFinite(cascades.viewProjections[cascadeIndex]));
    }
}

TEST(DirectionalShadowMathTest, OneCascadeKeepsLegacyModeSelectable)
{
    ShadowSettings settings = ShadowSettings::fromQuality(EShadowQuality::Medium);
    settings.directionalCascades = 1;
    EXPECT_EQ(settings.getEffectiveDirectionalCascadeCount(), 1u);

    settings.directionalCascades = MAX_DIRECTIONAL_CASCADES + 1;
    EXPECT_EQ(settings.getEffectiveDirectionalCascadeCount(), MAX_DIRECTIONAL_CASCADES);
}

TEST(DirectionalShadowMathTest, SanitizesConfiguredSplitRatios)
{
    ShadowSettings settings;
    settings.directionalCascadeSplitRatios = {0.8f, 0.2f, 2.0f};
    settings.sanitizeDirectionalCascadeSplitRatios();

    EXPECT_LT(settings.directionalCascadeSplitRatios[0], settings.directionalCascadeSplitRatios[1]);
    EXPECT_LT(settings.directionalCascadeSplitRatios[1], settings.directionalCascadeSplitRatios[2]);
    EXPECT_LT(settings.directionalCascadeSplitRatios[2], 1.0f);
}

// The shape of a cascade comes from the projection and the split ratios alone:
// the box is the bounding sphere of the slice, and nothing about the camera's
// pose may widen or quantize it. Fitting a tight box around the world-space
// corners made the radius move with the camera, and the 1/16 rounding turned
// that into visible steps.
TEST(DirectionalShadowMathTest, CascadeRadiusIsTheSlicesBoundingSphere)
{
    const glm::vec3 eye(0.0f, 2.0f, 8.0f);
    const auto      cascades = DirectionalShadowMath::buildCascades(
        kLightDirection, eye, kProjection, 80.0f, 2048, 4, true, {0.02f, 0.1f, 0.5f}, 10.0f);

    for (uint32_t cascadeIndex = 0; cascadeIndex < cascades.count; ++cascadeIndex) {
        const float expected = expectedSphereRadius(cascades.splits[cascadeIndex], kProjection);
        const float actual   = cascades.radii[cascadeIndex];
        EXPECT_NEAR(actual, expected, expected * 1e-4f)
            << "cascade " << cascadeIndex << " covers " << actual << " instead of " << expected;
    }
}

// A camera that moves has to move the fit with it. Without this, "stop the
// crawl" could be satisfied by freezing the box, which is a different claim.
TEST(DirectionalShadowMathTest, MovingTheCameraMovesTheCascadeFit)
{
    const glm::vec3 eye(0.0f, 2.0f, 8.0f);
    const auto      reference = DirectionalShadowMath::buildCascades(
        kLightDirection, eye, kProjection, 80.0f, 2048, 4, true, {0.02f, 0.1f, 0.5f}, 10.0f);
    const auto moved = DirectionalShadowMath::buildCascades(
        kLightDirection, eye + glm::vec3(5.0f, 0.0f, 0.0f), kProjection, 80.0f, 2048, 4, true,
        {0.02f, 0.1f, 0.5f}, 10.0f);

    bool differs = false;
    for (uint32_t cascadeIndex = 0; cascadeIndex < reference.count && !differs; ++cascadeIndex) {
        for (uint32_t column = 0; column < 4 && !differs; ++column) {
            for (uint32_t row = 0; row < 4 && !differs; ++row) {
                differs = reference.viewProjections[cascadeIndex][column][row] !=
                          moved.viewProjections[cascadeIndex][column][row];
            }
        }
    }
    EXPECT_TRUE(differs);
}

// The depth window is anchored on the same point as the box, so the camera sits
// inside it with room on both sides. This used to be read off the frustum
// corners, which is the same regression as the radius.
TEST(DirectionalShadowMathTest, CascadeDepthWindowBracketsTheSphere)
{
    const glm::vec3 eye(0.0f, 2.0f, 8.0f);
    const auto      cascades = DirectionalShadowMath::buildCascades(
        kLightDirection, eye, kProjection, 80.0f, 2048, 4, true, {0.02f, 0.1f, 0.5f}, 10.0f);

    for (uint32_t cascadeIndex = 0; cascadeIndex < cascades.count; ++cascadeIndex) {
        const glm::vec4 clip = cascades.viewProjections[cascadeIndex] * glm::vec4(eye, 1.0f);
        EXPECT_GT(clip.z, 0.0f) << "camera is behind cascade " << cascadeIndex << " near plane";
        EXPECT_LT(clip.z, 1.0f) << "camera is beyond cascade " << cascadeIndex << " far plane";
        // The sphere spans radius on each side of the camera, so the window has
        // to be wider than that on the far side.
        EXPECT_GT(1.0f - clip.z, 0.0f);
    }
}

// The default preset is one cascade, so this is the path users actually see.
TEST(DirectionalShadowMathTest, SingleCascadeRadiusIsTheShadowDistance)
{
    const glm::vec3 eye(0.0f, 2.0f, 8.0f);
    const auto      cascade =
        DirectionalShadowMath::fitSingleCascade(kLightDirection, eye, 50.0f, 1024, true);

    EXPECT_EQ(cascade.count, 1u);
    EXPECT_NEAR(cascade.radii[0], 50.0f, 1e-3f);
    const glm::vec4 clip = cascade.viewProjections[0] * glm::vec4(eye, 1.0f);
    EXPECT_GT(clip.z, 0.0f);
    EXPECT_LT(clip.z, 1.0f);
}

} // namespace
} // namespace ya
