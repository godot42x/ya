#pragma once

// Spot shadows land in a 2D-array map (one layer per shadowed spot), so the
// projection and the compare are the same on every tier. This is the spot
// sampling seam: a tier without sampler2DArray replaces this file's body and
// every shading path keeps its one call.
#include "Common/ShadowPcf.slang"

// Shadow factor (1 = occluded) for one spot's slice. Behind the light or
// outside the slice there is no information, which means lit.
float spotShadowTerm(Sampler2DArray map, float4 lightSpace, uint slice, float bias, float texelSize, uint filter)
{
    if (lightSpace.w <= 0.0) {
        return 0.0;
    }
    float3 ndc = lightSpace.xyz / lightSpace.w;
    float2 uv  = ndc.xy * 0.5 + 0.5;
    if (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0 || ndc.z < 0.0 || ndc.z > 1.0) {
        return 0.0;
    }
    return shadowPcf(map, uv, slice, ndc.z, bias, texelSize, filter);
}
