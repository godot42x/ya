#pragma once

// The directional shadow compare with the View's filter tier applied. Map,
// texel size and tier come in as parameters so deferred and both forward paths
// run the same loop instead of each growing its own idea of softness.
float shadowPcf(Sampler2DArray map, float2 uv, uint layer, float compareDepth, float bias, float texelSize, uint filter)
{
    if (filter == 0u || texelSize <= 0.0) {
        return (compareDepth - bias) > map.Sample(float3(uv, float(layer))).r ? 1.0 : 0.0;
    }

    int   radius = filter == 1u ? 1 : 2;
    float shadow = 0.0;
    int   count  = 0;
    for (int y = -radius; y <= radius; ++y) {
        for (int x = -radius; x <= radius; ++x) {
            float2 sampleUv = clamp(uv + float2(x, y) * texelSize, float2(0.0), float2(1.0));
            shadow += (compareDepth - bias) > map.Sample(float3(sampleUv, float(layer))).r ? 1.0 : 0.0;
            count += 1;
        }
    }
    return shadow / max(float(count), 1.0);
}
