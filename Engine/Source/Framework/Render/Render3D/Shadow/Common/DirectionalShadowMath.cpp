#include "Render3D/Shadow/Common/DirectionalShadowMath.h"

#include "Core/Math/Math.h"

#include <algorithm>
#include <cmath>

namespace ya::DirectionalShadowMath
{

namespace
{

struct ProjectionFacts
{
    float nearPlane   = 0.1f;
    float farPlane    = 100.0f;
    float tanHalfFovY = 1.0f;
    float aspect      = 1.0f;
};

ProjectionFacts readProjection(const glm::mat4& projection)
{
    ProjectionFacts facts{};
    // A perspective projection carries everything the fit needs: near and far in
    // the third column, the vertical half-angle and the aspect ratio on the
    // diagonal. Reading them here is what lets a cascade be a function of the
    // projection and the split ratios alone -- the eight world-space frustum
    // corners made the answer depend on where the camera happened to point.
    // glm::perspectiveRH_ZO writes f/(n-f) and f*n/(n-f), so b/a is the near plane
    // and the far plane follows from the same two entries.
    const float a     = projection[2][2];
    const float b     = projection[3][2];
    facts.nearPlane   = (std::abs(a) > 1e-6f) ? b / a : 0.1f;
    facts.farPlane    = (std::abs(1.0f + a) > 1e-6f) ? a * facts.nearPlane / (1.0f + a) : 100.0f;
    facts.tanHalfFovY = 1.0f / std::max(projection[1][1], 1e-6f);
    facts.aspect      = projection[1][1] / std::max(projection[0][0], 1e-6f);
    return facts;
}

/// Bounding sphere of the frustum slice that ends at the given distance: the
/// camera is the centre, so the radius holds for every view direction. That is
/// the whole point -- a tight box around the slice reshapes itself when the
/// camera turns, and a box that reshapes itself crawls.
float radiusAt(float distance, const ProjectionFacts& projection)
{
    const float t = projection.tanHalfFovY;
    return distance * std::sqrt(1.0f + t * t * (1.0f + projection.aspect * projection.aspect));
}

} // namespace

glm::mat4 fitCascade(const glm::vec3& cameraPosition,
                     const glm::vec3& lightDirection,
                     float            radius,
                     float            nearPlane,
                     float            farPlane,
                     uint32_t         shadowResolution,
                     bool             bStableFit)
{
    const glm::vec3 direction = glm::normalize(lightDirection);
    const glm::vec3 worldUp = std::abs(glm::dot(direction, glm::vec3(0, 1, 0))) > 0.98f
                                  ? glm::vec3(0, 0, 1)
                                  : glm::vec3(0, 1, 0);
    const float     r        = std::max(radius, 0.5f);
    const glm::vec3 eye      = cameraPosition - direction * (r * 2.0f);
    glm::mat4       view     = FMath::lookAt(eye, cameraPosition, worldUp);

    if (bStableFit) {
        // Snap the anchor to whole texels. The anchor is the camera position, so
        // a camera that only turns keeps the same texel origin; snapping anything
        // derived from the view direction would put the crawl back.
        const float     texelWorld       = (r * 2.0f) / static_cast<float>(std::max(1u, shadowResolution));
        const glm::vec3 anchorLightSpace = glm::vec3(view * glm::vec4(cameraPosition, 1.0f));
        const glm::vec2 snapped =
            glm::floor(glm::vec2(anchorLightSpace) / texelWorld) * texelWorld;
        view = glm::translate(glm::mat4(1.0f),
                              glm::vec3(snapped - glm::vec2(anchorLightSpace), 0.0f)) *
               view;
    }

    return FMath::orthographic(-r, r, -r, r, nearPlane, farPlane) * view;
}

CascadeData fitSingleCascade(const glm::vec3& lightDirection,
                           const glm::vec3& cameraPosition,
                           float            shadowDistance,
                           uint32_t         shadowResolution,
                           bool             bStableFit)
{
    // One cascade covers the whole shadow distance behind the camera, so its
    // radius is that distance rather than a slice's bounding sphere. The eye is
    // still the camera: this path used to sit half the distance ahead of it,
    // which made the box slide when the camera turned in place.
    const float radius    = std::max(shadowDistance, 1.0f);
    const float nearPlane = 0.1f;
    const float farPlane  = std::max(radius * 4.0f, nearPlane + 1.0f);
    CascadeData result{};
    result.count            = 1;
    result.splits[0]        = shadowDistance;
    result.radii[0]         = radius;
    result.viewProjections[0] = fitCascade(cameraPosition,
                                           lightDirection,
                                           radius,
                                           nearPlane,
                                           farPlane,
                                           shadowResolution,
                                           bStableFit);
    return result;
}

CascadeData buildCascades(const glm::vec3& lightDirection,
                          const glm::vec3& cameraPosition,
                          const glm::mat4& cameraProjection,
                          float            shadowDistance,
                          uint32_t         shadowResolution,
                          uint32_t         cascadeCount,
                          bool             bStableFit,
                          const std::array<float, MAX_DIRECTIONAL_CASCADES - 1>& splitRatios,
                          float depthRangeMultiplier)
{
    CascadeData result{};
    result.count = std::clamp(cascadeCount, 1u, static_cast<uint32_t>(MAX_DIRECTIONAL_CASCADES));

    const ProjectionFacts projection = readProjection(cameraProjection);
    const float cameraNear = std::max(projection.nearPlane, 0.01f);
    const float cameraFar  = std::max(projection.farPlane, cameraNear + 0.1f);
    const float effectiveFar = std::clamp(shadowDistance, cameraNear + 0.1f, cameraFar);

    constexpr float MIN_SPLIT_GAP = 0.001f;
    float           previousRatio = 0.0f;
    for (uint32_t cascadeIndex = 0; cascadeIndex + 1 < result.count; ++cascadeIndex) {
        const float maxRatio = 1.0f - MIN_SPLIT_GAP * static_cast<float>(result.count - cascadeIndex - 1);
        const float ratio = std::clamp(
            splitRatios[cascadeIndex], previousRatio + MIN_SPLIT_GAP, maxRatio);
        result.splits[cascadeIndex] = cameraNear + (effectiveFar - cameraNear) * ratio;
        previousRatio               = ratio;
    }
    result.splits[result.count - 1] = effectiveFar;

    const float zMultiplier = std::max(depthRangeMultiplier, 1.0f);
    for (uint32_t cascadeIndex = 0; cascadeIndex < result.count; ++cascadeIndex) {
        // The window is measured from the camera-anchored eye, so its depth
        // extent is the same sphere the radius describes: r behind the anchor to
        // 3r in front of it. The multiplier widens that window symmetrically, the
        // way it did when the extent came from the frustum corners.
        const float radius    = radiusAt(result.splits[cascadeIndex], projection);
        result.radii[cascadeIndex] = radius;
        const float nearPlane = std::max(0.1f, radius / zMultiplier);
        const float farPlane  = std::max(nearPlane + 1.0f, 3.0f * radius * zMultiplier);
        result.viewProjections[cascadeIndex] = fitCascade(cameraPosition,
                                                          lightDirection,
                                                          radius,
                                                          nearPlane,
                                                          farPlane,
                                                          shadowResolution,
                                                          bStableFit);
    }

    return result;
}

} // namespace ya::DirectionalShadowMath
