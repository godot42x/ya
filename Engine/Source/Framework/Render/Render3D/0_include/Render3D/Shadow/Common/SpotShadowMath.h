#pragma once

#include "Core/Api.h"
#include "RHI/RenderDefines.h"

namespace ya::SpotShadowMath
{

/// The one view a spot light renders into its slice: a square perspective
/// frustum around the authored cone, so the slice holds exactly the light cone.
struct SpotShadowView
{
    glm::mat4 view{1.0f};
    glm::mat4 projection{1.0f};
    glm::mat4 viewProjection{1.0f};
};

/// `outerConeAngleDegrees` is the authored outer cone; the frustum opens to
/// twice that half-angle, clamped so a degenerate cone still yields a usable
/// projection instead of a zero-area one.
[[nodiscard]] YA_RENDER_3D_API SpotShadowView buildView(const glm::vec3& position,
                                                        const glm::vec3& direction,
                                                        float            outerConeAngleDegrees,
                                                        float            nearPlane,
                                                        float            farPlane);

} // namespace ya::SpotShadowMath
