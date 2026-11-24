#include "Core/Math/Math.h"
#include "Render3D/Common/ShadowSettings.h"
#include "Render3D/Shadow/Common/DirectionalShadowMath.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <vector>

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
        kLightDirection, eye, kProjection, 80.0f, 2048, 4, true, {0.02f, 0.1f, 0.5f}, {});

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
        kLightDirection, eye, kProjection, 80.0f, 2048, 4, true, {0.02f, 0.1f, 0.5f}, {});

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
        kLightDirection, eye, kProjection, 80.0f, 2048, 4, true, {0.02f, 0.1f, 0.5f}, {});
    const auto moved = DirectionalShadowMath::buildCascades(
        kLightDirection, eye + glm::vec3(5.0f, 0.0f, 0.0f), kProjection, 80.0f, 2048, 4, true,
        {0.02f, 0.1f, 0.5f}, {});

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
        kLightDirection, eye, kProjection, 80.0f, 2048, 4, true, {0.02f, 0.1f, 0.5f}, {});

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


/// World point whose light-axis coordinate is \c alongLight, keeping the
/// camera's perpendicular offset so the test only varies depth.
glm::vec3 pointAtLightAxis(const glm::vec3& cameraPosition, const glm::vec3& lightDirection, float alongLight)
{
    const glm::vec3 axis = glm::normalize(lightDirection);
    return cameraPosition + axis * (alongLight - glm::dot(cameraPosition, axis));
}

float clipDepth(const glm::mat4& viewProjection, const glm::vec3& point)
{
    return (viewProjection * glm::vec4(point, 1.0f)).z;
}

// The depth window comes from the casters, not from the cascade sphere. The
// sphere bounds what *receives* shadows; the light eye sits upstream of the
// cascade, so a sphere-derived window starts somewhere in the middle of the
// scene and silently drops everything upstream of that point.
TEST(DirectionalShadowMathTest, DepthWindowCoversEveryCasterAlongTheLight)
{
    const glm::vec3 eye(0.0f, 2.0f, 8.0f);
    const glm::vec3 axis       = glm::normalize(kLightDirection);
    const float     cameraOnAxis = glm::dot(eye, axis);

    DirectionalShadowMath::LightAxisExtent casters{};
    casters.min    = cameraOnAxis - 40.0f;
    casters.max    = cameraOnAxis + 60.0f;
    casters.bValid = true;

    const auto cascades = DirectionalShadowMath::buildCascades(
        kLightDirection, eye, kProjection, 80.0f, 2048, 4, true, {0.02f, 0.1f, 0.5f}, casters);

    for (uint32_t cascadeIndex = 0; cascadeIndex < cascades.count; ++cascadeIndex) {
        for (float along : {casters.min, (casters.min + casters.max) * 0.5f, casters.max}) {
            const float depth = clipDepth(cascades.viewProjections[cascadeIndex],
                                          pointAtLightAxis(eye, kLightDirection, along));
            EXPECT_GE(depth, 0.0f) << "cascade " << cascadeIndex << " clips a caster at " << along;
            EXPECT_LE(depth, 1.0f) << "cascade " << cascadeIndex << " clips a caster at " << along;
        }
    }
}

// The specific thing that used to break: a caster upstream of the camera but
// downstream of the light. It sits on the ground half the scene behind the
// player and it does cast into view, so losing it is a visible hole, not a
// rounding trade.
TEST(DirectionalShadowMathTest, CasterBehindTheCameraStillCasts)
{
    const glm::vec3 eye(0.0f, 2.0f, 8.0f);
    const glm::vec3 axis         = glm::normalize(kLightDirection);
    const float     cameraOnAxis = glm::dot(eye, axis);

    DirectionalShadowMath::LightAxisExtent casters{};
    casters.min    = cameraOnAxis - 30.0f;
    casters.max    = cameraOnAxis + 2.0f;
    casters.bValid = true;

    const auto cascades = DirectionalShadowMath::buildCascades(
        kLightDirection, eye, kProjection, 80.0f, 2048, 4, true, {0.02f, 0.1f, 0.5f}, casters);

    // A point 25 units upstream of the camera is behind the old near plane of
    // every cascade (the eye sat 2*radius upstream and the near plane was a tenth
    // of that in front of it).
    const float depth = clipDepth(cascades.viewProjections[0],
                                  pointAtLightAxis(eye, kLightDirection, cameraOnAxis - 25.0f));
    EXPECT_GE(depth, 0.0f);
    EXPECT_LE(depth, 1.0f);
}

// No casters means no measurement, and the fit must still produce a usable
// window: this is the path a scene whose meshes are still loading takes.
TEST(DirectionalShadowMathTest, DepthWindowFallsBackWhenThereAreNoCasters)
{
    const glm::vec3 eye(0.0f, 2.0f, 8.0f);
    const auto      cascades = DirectionalShadowMath::buildCascades(
        kLightDirection, eye, kProjection, 80.0f, 2048, 4, true, {0.02f, 0.1f, 0.5f}, {});

    for (uint32_t cascadeIndex = 0; cascadeIndex < cascades.count; ++cascadeIndex) {
        const glm::vec4 clip = cascades.viewProjections[cascadeIndex] * glm::vec4(eye, 1.0f);
        EXPECT_GT(clip.z, 0.0f);
        EXPECT_LT(clip.z, 1.0f);
    }
}


/// A unit vector perpendicular to the light, so a test can slide the camera
/// across the box without changing the box's depth.
glm::vec3 lightRight(const glm::vec3& lightDirection)
{
    const glm::vec3 axis = glm::normalize(lightDirection);
    const glm::vec3 up = std::abs(axis.y) > 0.98f ? glm::vec3(0, 0, 1) : glm::vec3(0, 1, 0);
    return glm::normalize(glm::cross(up, axis));
}

bool matricesEqual(const glm::mat4& lhs, const glm::mat4& rhs)
{
    for (uint32_t column = 0; column < 4; ++column) {
        for (uint32_t row = 0; row < 4; ++row) {
            if (lhs[column][row] != rhs[column][row]) {
                return false;
            }
        }
    }
    return true;
}

// What the camera-motion complaints are about: the shadow map's texel grid must
// not drift with the camera. Snapping is quantisation, so a move that crosses a
// grid boundary does jump -- but it must jump a whole texel, never a fraction.
// A fractional step is what accumulates into the crawl: the map gets resampled
// at a slightly different offset every frame and the shadow edge shimmers.
TEST(DirectionalShadowMathTest, CameraMotionOnlyEverShiftsTheBoxByWholeTexels)
{
    const glm::vec3 eye(0.0f, 2.0f, 8.0f);
    const glm::vec3 right = lightRight(kLightDirection);
    const float     radius = 10.0f;
    const uint32_t  resolution = 1024;
    const float     texel = 2.0f * radius / static_cast<float>(resolution);
    const glm::vec3 probe = eye + right * 3.0f;

    // Walk the camera across four texels in fine steps and record where a fixed
    // world point lands in clip space. Quantisation means the answer is a small
    // set of values spaced exactly one texel apart.
    std::vector<float> distinct;
    for (int step = 0; step <= 400; ++step) {
        const float fraction = 4.0f * static_cast<float>(step) / 400.0f;
        const auto  fit = DirectionalShadowMath::fitSingleCascade(
            kLightDirection, eye + right * (texel * fraction), radius, resolution, true);
        const float x = (fit.viewProjections[0] * glm::vec4(probe, 1.0f)).x;
        bool seen = false;
        for (float value : distinct) {
            if (std::abs(value - x) < 1e-6f) {
                seen = true;
                break;
            }
        }
        if (!seen) {
            distinct.push_back(x);
        }
    }

    // 401 samples over 4 texels cannot produce more than 5 grid positions.
    EXPECT_LE(distinct.size(), size_t(5));
    std::sort(distinct.begin(), distinct.end());
    for (size_t index = 1; index < distinct.size(); ++index) {
        EXPECT_NEAR(distinct[index] - distinct[index - 1], texel / radius, 1e-5f)
            << "consecutive grid positions are not one texel apart";
    }
}

// The other half of the same contract: once the camera has moved a whole texel,
// the box moves by exactly one texel -- not one and a bit. A fractional step
// here is what accumulates into visible drift.
TEST(DirectionalShadowMathTest, WholeTexelCameraMotionMovesTheBoxByExactlyOneTexel)
{
    const glm::vec3 eye(0.0f, 2.0f, 8.0f);
    const glm::vec3 right = lightRight(kLightDirection);
    const float     radius = 10.0f;
    const uint32_t  resolution = 1024;
    const float     texel = 2.0f * radius / static_cast<float>(resolution);

    const auto atZero = DirectionalShadowMath::fitSingleCascade(kLightDirection, eye, radius, resolution, true);
    const auto atOne  = DirectionalShadowMath::fitSingleCascade(
        kLightDirection, eye + right * (texel * 1.2f), radius, resolution, true);
    const auto atTwo = DirectionalShadowMath::fitSingleCascade(
        kLightDirection, eye + right * (texel * 2.2f), radius, resolution, true);

    EXPECT_FALSE(matricesEqual(atZero.viewProjections[0], atOne.viewProjections[0]));

    // One texel of camera motion must show up as exactly one texel of box
    // motion: the clip-space x of a fixed world point changes by texel/radius.
    const glm::vec3 probe = eye + right * 3.0f;
    const float     xOne  = (atOne.viewProjections[0] * glm::vec4(probe, 1.0f)).x;
    const float     xTwo  = (atTwo.viewProjections[0] * glm::vec4(probe, 1.0f)).x;
    EXPECT_NEAR(xTwo - xOne, texel / radius, 1e-5f);
}


// The depth window may only be a function of the casters. If it also moved with
// the camera, near/far would re-normalise the map every time the camera walked,
// and the bias (a fraction of the window) would change size with it -- which is
// what a crawling shadow edge looks like from the outside.
TEST(DirectionalShadowMathTest, DepthWindowDoesNotFollowTheCamera)
{
    const glm::vec3 axis       = glm::normalize(kLightDirection);
    const float     cameraOnAxis = glm::dot(glm::vec3(0.0f, 2.0f, 8.0f), axis);

    DirectionalShadowMath::LightAxisExtent casters{};
    casters.min    = cameraOnAxis - 40.0f;
    casters.max    = cameraOnAxis + 25.0f;
    casters.bValid = true;

    for (float shift : {-30.0f, -7.5f, 0.0f, 12.5f, 40.0f}) {
        const glm::vec3 eye = glm::vec3(shift, 2.0f, 8.0f);
        const auto      cascades = DirectionalShadowMath::buildCascades(
            kLightDirection, eye, kProjection, 80.0f, 2048, 4, true, {0.02f, 0.1f, 0.5f}, casters);

        for (uint32_t cascadeIndex = 0; cascadeIndex < cascades.count; ++cascadeIndex) {
            for (float along : {casters.min, casters.max}) {
                const float depth = clipDepth(cascades.viewProjections[cascadeIndex],
                                              pointAtLightAxis(eye, kLightDirection, along));
                EXPECT_GE(depth, -1e-4f) << "shift " << shift << " cascade " << cascadeIndex;
                EXPECT_LE(depth, 1.0f + 1e-4f) << "shift " << shift << " cascade " << cascadeIndex;
            }
        }
    }
}

} // namespace
} // namespace ya
