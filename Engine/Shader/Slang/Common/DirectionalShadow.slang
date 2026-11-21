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
    return biasTexels * texelSize * lerp(3.0, 1.0, ndotl);
}
