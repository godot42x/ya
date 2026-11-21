#include "Render3D/Shadow/Common/SpotShadowMath.h"

#include <gtest/gtest.h>

#include <cmath>

namespace ya
{
namespace
{

struct Ndc { float x; float y; float z; float w; };

Ndc project(const glm::mat4& mvp, const glm::vec3& point)
{
    const glm::vec4 clip = mvp * glm::vec4(point, 1.0f);
    return Ndc{clip.x, clip.y, clip.z, clip.w};
}

bool isFinite(const glm::mat4& matrix)
{
    for (int column = 0; column < 4; ++column) {
        for (int row = 0; row < 4; ++row) {
            if (!std::isfinite(matrix[column][row])) return false;
        }
    }
    return true;
}

TEST(SpotShadowMathTest, TheLightAxisProjectsToTheCentreOfTheSlice)
{
    const glm::vec3 position{1.0f, 2.0f, 3.0f};
    const glm::vec3 direction{0.0f, -1.0f, 0.0f};
    const auto view = SpotShadowMath::buildView(position, direction, 45.0f, 0.1f, 50.0f);

    const Ndc ndc = project(view.viewProjection, position + direction * 5.0f);
    ASSERT_GT(ndc.w, 0.0f);
    EXPECT_NEAR(ndc.x / ndc.w, 0.0f, 1.0e-4f);
    EXPECT_NEAR(ndc.y / ndc.w, 0.0f, 1.0e-4f);
}

TEST(SpotShadowMathTest, AnOffAxisPointInsideTheConeStaysInsideTheSlice)
{
    const glm::vec3 position{0.0f, 5.0f, 0.0f};
    const glm::vec3 direction{0.0f, -1.0f, 0.0f};
    const auto view = SpotShadowMath::buildView(position, direction, 45.0f, 0.1f, 50.0f);

    // 3 units sideways at 5 units down: inside a 45 degree outer cone.
    const glm::vec3 point = position + direction * 5.0f + glm::vec3(3.0f, 0.0f, 0.0f);
    const Ndc ndc = project(view.viewProjection, point);
    ASSERT_GT(ndc.w, 0.0f);
    EXPECT_LE(std::fabs(ndc.x / ndc.w), 1.0f);
    EXPECT_LE(std::fabs(ndc.y / ndc.w), 1.0f);
}

TEST(SpotShadowMathTest, AWiderConeKeepsTheSameOffAxisPointFurtherInside)
{
    const glm::vec3 position{0.0f, 5.0f, 0.0f};
    const glm::vec3 direction{0.0f, -1.0f, 0.0f};
    const glm::vec3 point = position + direction * 5.0f + glm::vec3(3.0f, 0.0f, 0.0f);

    const auto narrow = SpotShadowMath::buildView(position, direction, 20.0f, 0.1f, 50.0f);
    const auto wide   = SpotShadowMath::buildView(position, direction, 70.0f, 0.1f, 50.0f);

    // The slice's x/y depend on the up hint, so compare the radial distance.
    const auto magnitude = [&point](const SpotShadowMath::SpotShadowView& view) {
        const Ndc ndc = project(view.viewProjection, point);
        return glm::length(glm::vec2{ndc.x / ndc.w, ndc.y / ndc.w});
    };
    EXPECT_LT(magnitude(wide), magnitude(narrow));
}

TEST(SpotShadowMathTest, DegenerateInputsStillProduceAUsableView)
{
    const auto view = SpotShadowMath::buildView(glm::vec3{0.0f}, glm::vec3{0.0f}, 0.0f, 0.0f, 0.0f);

    EXPECT_TRUE(isFinite(view.view));
    EXPECT_TRUE(isFinite(view.projection));
    EXPECT_TRUE(isFinite(view.viewProjection));
    const Ndc ndc = project(view.viewProjection, glm::vec3{0.0f, 0.0f, -5.0f});
    EXPECT_GT(ndc.w, 0.0f);
}

} // namespace
} // namespace ya
