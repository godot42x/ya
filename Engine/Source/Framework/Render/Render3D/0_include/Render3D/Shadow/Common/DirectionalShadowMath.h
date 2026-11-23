#pragma once

#include "RHI/RenderDefines.h"
#include "Core/Api.h"

#include <array>

namespace ya::DirectionalShadowMath
{

struct CascadeData
{
    std::array<glm::mat4, MAX_DIRECTIONAL_CASCADES> viewProjections{};
    std::array<float, MAX_DIRECTIONAL_CASCADES>     splits{};
    /// Half-extent of the light-space box, in world units. It is the fit's shape,
    /// kept so callers can assert it and so a future cache key need not re-derive
    /// it from the matrix (the matrix mixes the light basis into [0][0]).
    std::array<float, MAX_DIRECTIONAL_CASCADES>     radii{};
    uint32_t                                        count = 1;
};

/// One light-space box anchored at the camera position, sized by radius. Shared
/// by the single-cascade path and every cascade: both used to fit the box around
/// the frustum corners, which slid when the camera turned in place.
[[nodiscard]] YA_RENDER_3D_API glm::mat4 fitCascade(const glm::vec3& cameraPosition,
                                                    const glm::vec3& lightDirection,
                                                    float            radius,
                                                    float            nearPlane,
                                                    float            farPlane,
                                                    uint32_t         shadowResolution,
                                                    bool             bStableFit);

/// The single-cascade policy: radius is the whole shadow distance, the anchor is
/// the camera.
[[nodiscard]] YA_RENDER_3D_API CascadeData fitSingleCascade(const glm::vec3& lightDirection,
                                                          const glm::vec3& cameraPosition,
                                                          float            shadowDistance,
                                                          uint32_t         shadowResolution,
                                                          bool             bStableFit);

/// CSM: each cascade is the bounding sphere of its slice, centred on the camera.
/// Reads near/far and the half-angle from the projection, so the result depends
/// on the projection and the split ratios alone -- not on where the camera
/// points.
[[nodiscard]] YA_RENDER_3D_API CascadeData buildCascades(const glm::vec3& lightDirection,
                                        const glm::vec3& cameraPosition,
                                        const glm::mat4& cameraProjection,
                                        float            shadowDistance,
                                        uint32_t         shadowResolution,
                                        uint32_t         cascadeCount,
                                        bool             bStableFit,
                                        const std::array<float, MAX_DIRECTIONAL_CASCADES - 1>& splitRatios,
                                        float depthRangeMultiplier);

} // namespace ya::DirectionalShadowMath
