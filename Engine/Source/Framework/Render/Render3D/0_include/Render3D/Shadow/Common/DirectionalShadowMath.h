#pragma once

#include "RHI/RenderDefines.h"
#include "Core/Api.h"

#include <array>

namespace ya::DirectionalShadowMath
{

/// Extent of the shadow casters along the light axis, in world units: the
/// projection of every caster's world AABB onto the light direction, measured
/// as \c dot(point, lightDirection).
///
/// The depth window comes from this rather than from the cascade sphere. The
/// sphere bounds the receivers, not the casters, and the light eye sits upstream
/// of the cascade: a sphere-based window therefore starts somewhere in the
/// middle of the scene and silently drops whatever is upstream of it.
struct LightAxisExtent
{
    float min    = 0.0f;
    float max    = 0.0f;
    bool  bValid = false;
};

struct CascadeData
{
    std::array<glm::mat4, MAX_DIRECTIONAL_CASCADES> viewProjections{};
    std::array<float, MAX_DIRECTIONAL_CASCADES>     splits{};
    /// Half-extent of the light-space box, in world units. It is the fit's shape,
    /// kept so callers can assert it and so a future cache key need not re-derive
    /// it from the matrix (the matrix mixes the light basis into [0][0]).
    std::array<float, MAX_DIRECTIONAL_CASCADES>     radii{};
    /// Depth window (far - near) of each cascade, in world units. The shading
    /// bias is expressed in texels, so turning it into a depth fraction needs
    /// this cascade own window, not an assumed one.
    std::array<float, MAX_DIRECTIONAL_CASCADES>     depthRanges{};
    uint32_t                                        count = 1;
};

/// One light-space box: \c radius is its half-extent across the light axis, and
/// the eye sits at light-axis coordinate \c eyeAlongLight with the camera's own
/// perpendicular offset, so the box stays centred on the camera while its depth
/// window is free to cover the casters.
[[nodiscard]] YA_RENDER_3D_API glm::mat4 fitCascade(const glm::vec3& cameraPosition,
                                                    const glm::vec3& lightDirection,
                                                    float            radius,
                                                    float            eyeAlongLight,
                                                    float            nearPlane,
                                                    float            farPlane,
                                                    uint32_t         shadowResolution,
                                                    bool             bStableFit);

/// The single-cascade policy: radius is the whole shadow distance, the anchor is
/// the camera. Depth window is the box's own extent, since one cascade has no
/// slice to measure casters against.
[[nodiscard]] YA_RENDER_3D_API CascadeData fitSingleCascade(const glm::vec3& lightDirection,
                                                          const glm::vec3& cameraPosition,
                                                          float            shadowDistance,
                                                          uint32_t         shadowResolution,
                                                          bool             bStableFit);

/// CSM: each cascade is the bounding sphere of its slice, centred on the camera.
/// Reads near/far and the half-angle from the projection, and the depth axis from
/// \c casterExtent (falling back to the box extent when there are no casters).
[[nodiscard]] YA_RENDER_3D_API CascadeData buildCascades(const glm::vec3& lightDirection,
                                        const glm::vec3& cameraPosition,
                                        const glm::mat4& cameraProjection,
                                        float            shadowDistance,
                                        uint32_t         shadowResolution,
                                        uint32_t         cascadeCount,
                                        bool             bStableFit,
                                        const std::array<float, MAX_DIRECTIONAL_CASCADES - 1>& splitRatios,
                                        const LightAxisExtent& casterExtent);

} // namespace ya::DirectionalShadowMath
