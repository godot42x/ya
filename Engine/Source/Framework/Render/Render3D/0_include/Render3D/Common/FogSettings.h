#pragma once

#include "Core/Api.h"

#include <glm/vec3.hpp>

#include <algorithm>
#include <cmath>

namespace ya
{

/// Fog: the air between the camera and a surface, as one colour term.
///
/// Two axes and nothing else. Distance decides how far the air reaches; height
/// decides how thick it is at that altitude. No scattering, no light shafts, no
/// volumetric shadowing -- those change what the term *is*, not how it is placed,
/// so they are not parameters of it.
struct YA_RENDER_3D_API FogSettings
{
    /// Off by default: an effect that is on by default moves every existing
    /// baseline, and this one changes the colour of every distant pixel.
    bool      bEnabled      = false;

    /// The colour distant surfaces converge to, in linear space (the space the
    /// View colour is in before tonemapping). Not a sRGB value: a fog colour
    /// picked from a colour wheel has to be converted before it lands here.
    glm::vec3 color{0.72f, 0.76f, 0.82f};

    /// Exponential-squared density, in 1/metre. The fog fraction at distance d is
    /// 1 - exp(-((max(0, d - startDistance) * density)^2)), so the value is
    /// "how quickly the air thickens", not "how far you can see".
    float density       = 0.01f;

    /// No fog closer than this, in metres. Without it every object near the
    /// camera takes a grey veil, which reads as a broken exposure rather than
    /// as distance.
    float startDistance = 5.0f;

    /// How quickly the air thins with altitude, in 1/metre: the density at a
    /// height of `baseHeight + h` is `density * exp(-heightFalloff * h)`. Zero
    /// means "the same air at every altitude", which is exactly distance fog, so
    /// a configuration that only wants F-01 leaves this at 0 and gets the same
    /// image to the last bit.
    float heightFalloff = 0.0f;

    /// The altitude the fog is densest at, in world metres (usually the ground
    /// the scene was authored against). Below it the density stays at `density`:
    /// air does not get thicker underground, and letting it would make a sunken
    /// room look like it is underwater.
    float baseHeight    = 0.0f;

    /// Whether this configuration asks for any work at all. A stage that checks
    /// this instead of `bEnabled` also refuses a density of zero, which would
    /// otherwise append a pass that provably cannot change a pixel.
    [[nodiscard]] bool isActive() const
    {
        return bEnabled && density > 0.0f;
    }
};

/// The fog fraction at a distance, in [0, 1): 0 means "no air", 1 means "the
/// surface is the fog colour".
///
/// A free function rather than a shader-only expression so the curve can be
/// tested where it is decided: the tests pin three (distance, density) pairs to
/// the values the shader is expected to produce.
[[nodiscard]] inline float fogAmount(float distanceMetres, float density, float startDistance)
{
    const float span = std::max(0.0f, distanceMetres - std::max(0.0f, startDistance));
    const float tau  = span * std::max(0.0f, density);
    return 1.0f - std::exp(-(tau * tau));
}

/// How thick the air is at one altitude, in [0, 1]: 1 at or below baseHeight,
/// falling off as exp(-heightFalloff * (y - baseHeight)) above it.
///
/// Zero falloff is exactly 1 everywhere -- not "almost 1" -- so a configuration
/// with no height term computes the distance fog bit for bit. That is a test, not
/// a hope: the F-01 captures are compared against it.
[[nodiscard]] inline float fogHeightFactor(float worldY, float heightFalloff, float baseHeight)
{
    if (heightFalloff <= 0.0f) {
        return 1.0f;
    }
    const float above = std::max(0.0f, worldY - baseHeight);
    return std::exp(-heightFalloff * above);
}

/// The density multiplier along one view ray, from the camera to the surface.
///
/// Averaged at the two ends of the ray instead of integrated: over the metres
/// that matter here the profile is nearly linear, and two samples need no
/// marching loop or per-pixel step budget. A ray that rises the whole way
/// therefore thins out, and one that stays at floor level keeps the ground
/// density -- which is the point of the term.
[[nodiscard]] inline float fogRayHeightFactor(float cameraY, float surfaceY,
                                              float heightFalloff, float baseHeight)
{
    return 0.5f * (fogHeightFactor(cameraY, heightFalloff, baseHeight) +
                   fogHeightFactor(surfaceY, heightFalloff, baseHeight));
}
/// A surface this fog leaves untouched: `distanceMetres` is not a real distance
/// (no depth was written there, e.g. the sky).
[[nodiscard]] inline bool fogMissesPixel(float distanceMetres)
{
    return !(distanceMetres > 0.0f) || !std::isfinite(distanceMetres);
}

} // namespace ya