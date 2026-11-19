#pragma once

#include "Core/Api.h"

#include <glm/vec3.hpp>

#include <algorithm>
#include <cmath>

namespace ya
{

/// Distance fog: the air between the camera and a surface, as one colour term.
///
/// v1 is distance only -- no height falloff, no scattering, no light shafts. The
/// parameters are the ones a distance fog needs and nothing else, so there is no
/// field here that some stage reads and another ignores.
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

/// A surface this fog leaves untouched: `distanceMetres` is not a real distance
/// (no depth was written there, e.g. the sky).
[[nodiscard]] inline bool fogMissesPixel(float distanceMetres)
{
    return !(distanceMetres > 0.0f) || !std::isfinite(distanceMetres);
}

} // namespace ya