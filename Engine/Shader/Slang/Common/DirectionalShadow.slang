#pragma once

// The two steps every directional path needs before a depth compare. Both live
// here because the three paths had three answers: the deferred path offset
// along the normal and sized its bias from the settings, the two forward paths
// used a literal and skipped the offset entirely.

// Move the sample off the surface along its normal. A shadow texel is a small
// area, not a point, so the queried position leaves the surface by about one
// texel's worth of world space.
float3 directionalNormalOffsetWorld(float3 worldPos, float3 worldNormal, float normalBiasWorld)
{
    return worldPos + normalize(worldNormal) * normalBiasWorld;
}

// Depth slack in the cascade's depth units. The cascade is orthographic, so one
// texel is texelSize of its depth range; the slope term widens the slack as the
// surface turns away from the light, where one texel covers more surface.
float directionalSlackWorld(float3 worldNormal, float3 lightDirection, float biasTexels, float texelSize)
{
    float ndotl = saturate(dot(normalize(worldNormal), normalize(lightDirection)));
    // 1.5 at grazing, 1.0 facing the light. It was 3.0 with no measurement
    // behind the number; 1.5 is where the old line settled after measuring that a
    // larger factor only widened the contact gap (the directional and point
    // passes cull front faces, so this slack buys peter-panning, not anti-acne).
    return biasTexels * texelSize * lerp(1.5, 1.0, ndotl);
}

// Which cascade a fragment reads, and whether it reads two of them.
//
// A fragment just past a split switches from the tighter cascade to the coarser
// one, and the two maps do not agree there: same geometry, different texel size
// and a different depth window. Without a blend the disagreement lands on a
// straight line across the image that moves with the camera. Mixing the two maps
// over a short band at the end of the finer cascade turns the line into a
// gradient.
struct CascadeSample
{
    uint  primary;
    uint  secondary;
    float blend;
};

// Share of a cascade's own depth range that is mixed with the next one. Small
// enough to keep the finer cascade's detail, wide enough that the seam does not
// snap between adjacent texels.
static const float DIRECTIONAL_CASCADE_BLEND_FRACTION = 0.1;

CascadeSample selectDirectionalCascadeBlend(float viewDepth, float4 splits, uint cascadeCount)
{
    const uint count = max(cascadeCount, 1u);
    uint       index = 0;
    for (uint i = 0; i + 1 < count; ++i)
    {
        if (viewDepth > splits[i])
        {
            index = i + 1;
        }
    }
    index = min(index, count - 1);

    CascadeSample sample;
    sample.primary   = index;
    sample.secondary = index;
    sample.blend     = 0.0;

    // The last cascade has nothing coarser to blend into.
    if (index + 1 >= count)
    {
        return sample;
    }

    const float nearEdge = (index == 0) ? 0.0 : splits[index - 1];
    const float farEdge  = splits[index];
    const float band     = max((farEdge - nearEdge) * DIRECTIONAL_CASCADE_BLEND_FRACTION, 1e-4);

    if (viewDepth > farEdge - band)
    {
        sample.secondary = index + 1;
        sample.blend     = saturate((viewDepth - (farEdge - band)) / band);
    }
    return sample;
}
