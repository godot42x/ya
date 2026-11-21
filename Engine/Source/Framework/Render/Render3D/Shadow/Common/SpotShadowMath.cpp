#include "Render3D/Shadow/Common/SpotShadowMath.h"

#include "Core/Math/Math.h"

#include <algorithm>
#include <cmath>

namespace ya::SpotShadowMath
{
namespace
{
/// The up hint must not be parallel to the light axis; pick the world axis the
/// axis leans on least.
[[nodiscard]] glm::vec3 upHintFor(const glm::vec3& direction)
{
    const glm::vec3 weights = glm::abs(direction);
    if (weights.x <= weights.y && weights.x <= weights.z) {
        return glm::vec3{1.0f, 0.0f, 0.0f};
    }
    if (weights.y <= weights.z) {
        return glm::vec3{0.0f, 1.0f, 0.0f};
    }
    return glm::vec3{0.0f, 0.0f, 1.0f};
}
} // namespace

SpotShadowView buildView(const glm::vec3& position,
                         const glm::vec3& direction,
                         float            outerConeAngleDegrees,
                         float            nearPlane,
                         float            farPlane)
{
    const glm::vec3 axis = glm::dot(direction, direction) > 0.0f ? glm::normalize(direction)
                                                                 : glm::vec3{0.0f, 0.0f, -1.0f};
    // Half the cone, clamped to (0, 90): a 0 degree cone has no frustum and a
    // 90 degree one is the singular case a perspective matrix cannot take.
    const float halfAngle = glm::radians(std::clamp(outerConeAngleDegrees, 0.5f, 89.0f));
    const float nearDistance = std::max(nearPlane, 1.0e-4f);
    const float farDistance  = std::max(farPlane, nearDistance + 1.0e-3f);

    SpotShadowView view{};
    view.view         = FMath::lookAt(position, position + axis, upHintFor(axis));
    view.projection   = FMath::perspective(2.0f * halfAngle, 1.0f, nearDistance, farDistance);
    view.viewProjection = view.projection * view.view;
    return view;
}

} // namespace ya::SpotShadowMath
