#pragma once

// The two steps every directional path needs before a depth compare. Both live
// here because the three paths had three answers: the deferred path offset
// along the normal and sized its bias from the settings, the two forward paths
// used a literal and skipped the offset entirely.

// Move the sample off the surface along its normal. A shadow texel is a small
// area, not a point, so the queried position leaves the surface by about one
// texel's worth of world space.
// normalBiasTexels counts the cascade's own texels, and texelWorld is how wide
// one of them is in world units (2*radius/resolution). Expressing the offset in
// texels is what keeps it the same relative amount at every cascade: the far
// cascade's texel is about ten times the near one's, so a fixed world offset was
// several texels near and a tenth of one far.
float3 directionalNormalOffsetWorld(float3 worldPos, float3 worldNormal, float normalBiasTexels, float texelWorld)
{
    return worldPos + normalize(worldNormal) * (normalBiasTexels * texelWorld);
}

// Depth slack as a fraction of this cascade's own depth window.
//
// The setting is a texel count, because that is the unit the author can reason
// about: one texel of the cascade is one step of the map's depth precision. One
// texel is texelWorld world units wide *across* the light axis, and the depth
// window is depthRange world units *along* it, so the fraction is
// texelWorld / depthRange. Skipping that division (using 1/resolution instead) is
// what made the bias collapse once the window grew to cover the casters: the
// same number then meant "one texel of a two-unit window" and the shadowed
// surface sampled its own depth.
//
// The slope term widens the slack as the surface turns away from the light, where
// one texel covers more surface.
float directionalSlackDepth(float3 worldNormal, float3 lightDirection, float biasTexels,
                            float texelWorld, float depthRange)
{
    float ndotl = saturate(dot(normalize(worldNormal), normalize(lightDirection)));
    // 1.5 at grazing, 1.0 facing the light: a larger factor only widened the
    // contact gap, because both shadow passes cull front faces.
    float worldSlack = biasTexels * texelWorld * lerp(1.5, 1.0, ndotl);
    return worldSlack / max(depthRange, 1.0e-4);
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
