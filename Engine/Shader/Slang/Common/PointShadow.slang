#pragma once

// Cube shadows store distance along the ray, not a normalized depth between two
// planes, so their slack is world distance. One texel of a face spans about
// distance/resolution world units at the fragment's range, which keeps the bias
// proportional to the light's reach instead of to a per-path constant.
float pointShadowSlackWorld(float distance, float texelSize)
{
    const float kSlackTexels = 2.0;
    return kSlackTexels * max(distance, 1.0) * max(texelSize, 0.0);
}
