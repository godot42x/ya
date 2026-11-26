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

constexpr float MIN_NEAR_PLANE = 0.1f;
/// Room in front of the nearest caster, so it is not clipped by the near plane.
constexpr float DEPTH_MARGIN = 0.1f;

} // namespace

glm::mat4 fitCascade(const glm::vec3& cameraPosition,
                     const glm::vec3& lightDirection,
                     float            radius,
                     float            eyeAlongLight,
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

    // The eye sits at a chosen light-axis coordinate with the camera's own
    // perpendicular offset. Its depth is a free parameter: an orthographic
    // projection does not move when the eye slides along its own axis, only the
    // depth window does.
    const float     cameraAlongLight = glm::dot(cameraPosition, direction);
    const glm::vec3 eye =
        cameraPosition + direction * (eyeAlongLight - cameraAlongLight);

    const glm::mat4 view = FMath::lookAt(eye, eye + direction, worldUp);

    // Rotation only; the translation is replaced below so that the box origin
    // lands on a world-anchored texel grid instead of following the camera.
    glm::mat4 rotation = view;
    rotation[3]       = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);

    // The light-space basis, taken from the matrix rather than re-derived, so
    // this cannot disagree with lookAt about which side is "right".
    const glm::vec3 lightX(rotation[0][0], rotation[1][0], rotation[2][0]);
    const glm::vec3 lightY(rotation[0][1], rotation[1][1], rotation[2][1]);
    const glm::vec3 lightZ(rotation[0][2], rotation[1][2], rotation[2][2]);

    // Where the camera lands on that grid. Snapping this -- rather than a
    // camera-relative offset -- is the entire anti-crawl mechanism: the origin
    // becomes a function of the camera's position quantised to whole texels, so
    // sub-texel motion changes nothing and a whole-texel move shifts the box by
    // exactly one texel. Anchoring it on the camera (i.e. snapping zero) would
    // leave the map resampled at a slightly different offset every frame.
    glm::vec2 origin(glm::dot(cameraPosition, lightX), glm::dot(cameraPosition, lightY));
    if (bStableFit) {
        const float texelWorld = (r * 2.0f) / static_cast<float>(std::max(1u, shadowResolution));
        origin = glm::floor(origin / texelWorld) * texelWorld;
    }

    // Depth stays measured from the eye, which is what the near/far window means.
    return FMath::orthographic(-r, r, -r, r, nearPlane, farPlane) *
           glm::translate(glm::mat4(1.0f),
                          glm::vec3(-origin.x, -origin.y, -glm::dot(eye, lightZ))) *
           rotation;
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
    const glm::vec3 direction = glm::normalize(lightDirection);
    const float     radius    = std::max(shadowDistance, 1.0f);
    const float     cameraAlongLight = glm::dot(cameraPosition, direction);
    const float     eyeAlongLight    = cameraAlongLight - radius * 2.0f;
    const float     nearPlane        = MIN_NEAR_PLANE;
    const float     farPlane         = std::max(nearPlane + 1.0f, radius * 4.0f);

    CascadeData result{};
    result.count              = 1;
    result.splits[0]          = shadowDistance;
    result.radii[0]           = radius;
    result.depthRanges[0]     = farPlane - nearPlane;
    result.viewProjections[0] = fitCascade(cameraPosition,
                                           lightDirection,
                                           radius,
                                           eyeAlongLight,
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
                          const LightAxisExtent& casterExtent)
{
    CascadeData result{};
    result.count = std::clamp(cascadeCount, 1u, static_cast<uint32_t>(MAX_DIRECTIONAL_CASCADES));

    const glm::vec3       direction = glm::normalize(lightDirection);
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

    // Every cascade shares one depth axis: the casters' extent along the light.
    // Each cascade then only differs in where its eye sits, and the window is
    // expressed relative to that eye. A caster behind the eye is upstream of the
    // light and cannot occlude anything, so clipping there is correct; a caster
    // between the old near plane and the eye is NOT, and that is what the sphere
    // window used to drop.
    const bool  bHasCasters = casterExtent.bValid && casterExtent.max > casterExtent.min;
    const float casterSpan  = bHasCasters ? std::max(casterExtent.max - casterExtent.min, 1.0f) : 0.0f;

    for (uint32_t cascadeIndex = 0; cascadeIndex < result.count; ++cascadeIndex) {
        const float radius = radiusAt(result.splits[cascadeIndex], projection);
        result.radii[cascadeIndex] = radius;

        float eyeAlongLight = glm::dot(cameraPosition, direction) - radius * 2.0f;
        float nearPlane     = std::max(MIN_NEAR_PLANE, radius * 0.5f);
        float farPlane      = std::max(nearPlane + 1.0f, radius * 4.0f);

        if (bHasCasters) {
            // Put the eye just upstream of the nearest caster so that nothing the
            // light can see falls in front of the near plane.
            // The near plane sits at the eye, and the eye sits DEPTH_MARGIN
            // upstream of the nearest caster, so the nearest caster lands just
            // inside depth 0 instead of exactly on the clip boundary.
            eyeAlongLight = casterExtent.min - DEPTH_MARGIN;
            nearPlane     = 0.0f;
            farPlane      = std::max(nearPlane + 1.0f, casterSpan + DEPTH_MARGIN);
        }

        result.depthRanges[cascadeIndex]     = farPlane - nearPlane;
        result.viewProjections[cascadeIndex] = fitCascade(cameraPosition,
                                                          lightDirection,
                                                          radius,
                                                          eyeAlongLight,
                                                          nearPlane,
                                                          farPlane,
                                                          shadowResolution,
                                                          bStableFit);
    }

    return result;
}

} // namespace ya::DirectionalShadowMath
