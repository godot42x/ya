#include "Common/ScreenSpace.slang"
#include "Common/Limits.slang"

// FXAA, applied to the display-encoded image the finalize pass produced.
//
// This is the edge-directed form (Lottes' FXAA 3.11 quality preset): luma
// range decides whether a pixel sits on an edge, the luma gradient of the 3x3
// neighbourhood gives the edge normal, and the blend is taken along that normal
// so a diagonal edge does not lose half a pixel. The subpixel term softens the
// *non*-edge case (thin features in flat areas) which is where plain edge
// detection leaves shimmer behind.
//
// Space: input and output are the same LDR image, one source texel per output
// pixel, so every tap uses explicit LOD 0. Implicit derivatives would let the
// hardware pick a mip from the neighbours, which is noise in a full-screen pass.

struct VertexOutput
{
    float4 clipPos : SV_Position;
    float2 uv : TEXCOORD_UV;
};

struct PushConstants
{
    float2 texelSize;       // one source texel in uv units
    float  subpixelQuality; // cap on the subpixel (non-edge) softening, 0 disables it
    float  edgeThreshold;   // relative luma range a pixel must exceed to count as an edge
};

[[vk::push_constant]] PushConstants pc;

Texture2D<float4> inputTexture : register(t0, space0);
SamplerState inputSampler : register(s0, space0);

static const float FXAA_SPAN_MAX      = 8.0;
static const float FXAA_REDUCE_MUL    = 1.0 / 8.0;
static const float FXAA_REDUCE_MIN    = 1.0 / 128.0;
static const float FXAA_SUBPIX_TRIM   = 1.0 / 4.0;
static const float FXAA_MIN_THRESHOLD = 1.0 / 16.0;

float fxaaLuma(float3 rgb)
{
    return dot(rgb, float3(0.299, 0.587, 0.114));
}

float4 fxaaSample(float2 uv)
{
    return inputTexture.SampleLevel(inputSampler, uv, 0.0);
}

[shader("vertex")]
void vertMain(uint vertexId : SV_VertexID, out VertexOutput output)
{
    float2 pos;
    if (vertexId == 0) {
        pos = float2(-1.0, -1.0);
    }
    else if (vertexId == 1) {
        pos = float2(3.0, -1.0);
    }
    else {
        pos = float2(-1.0, 3.0);
    }

    // Same orientation as the finalize pass: both draw the full-screen triangle
    // with an unflipped viewport, so the uv derivation matches BasicPostprocessing.
    output.uv = screenUVFromClipPos(pos);
    output.clipPos = float4(pos, 0.0, 1.0);
}

[shader("fragment")]
float4 fragMain(VertexOutput input) : SV_Target
{
    const float2 uv    = input.uv;
    const float2 texel = pc.texelSize;

    const float4 center = fxaaSample(uv);
    const float  lumaM  = fxaaLuma(center.rgb);

    const float lumaN = fxaaLuma(fxaaSample(uv + float2(0.0, -1.0) * texel).rgb);
    const float lumaS = fxaaLuma(fxaaSample(uv + float2(0.0, 1.0) * texel).rgb);
    const float lumaW = fxaaLuma(fxaaSample(uv + float2(-1.0, 0.0) * texel).rgb);
    const float lumaE = fxaaLuma(fxaaSample(uv + float2(1.0, 0.0) * texel).rgb);

    const float lumaMin = min(lumaM, min(min(lumaN, lumaS), min(lumaW, lumaE)));
    const float lumaMax = max(lumaM, max(max(lumaN, lumaS), max(lumaW, lumaE)));
    const float lumaRange = lumaMax - lumaMin;

    // Subpixel term: pull the centre towards the local average luma, but only
    // where the neighbourhood is close enough to flat that the "edge" is really
    // one thin feature. Flat pixels come back untouched once this is 0.
    const float lumaAverage = (lumaN + lumaS + lumaW + lumaE) * 0.25;
    const float rangeL      = abs(lumaAverage - lumaM);
    float       blendL      = saturate((rangeL / max(lumaRange, 1.0 / 256.0) - FXAA_SUBPIX_TRIM) / (1.0 - FXAA_SUBPIX_TRIM));
    blendL                  = min(saturate(pc.subpixelQuality), blendL);
    const float3 subpixelRgb = lerp(center.rgb, float3(lumaAverage, lumaAverage, lumaAverage), blendL);

    // Nothing here is an edge at this scale: keep the (possibly softened)
    // centre rather than blending unrelated neighbours.
    if (lumaRange < max(FXAA_MIN_THRESHOLD, lumaMax * max(pc.edgeThreshold, 0.0))) {
        return float4(subpixelRgb, center.a);
    }

    const float lumaNW = fxaaLuma(fxaaSample(uv + float2(-1.0, -1.0) * texel).rgb);
    const float lumaNE = fxaaLuma(fxaaSample(uv + float2(1.0, -1.0) * texel).rgb);
    const float lumaSW = fxaaLuma(fxaaSample(uv + float2(-1.0, 1.0) * texel).rgb);
    const float lumaSE = fxaaLuma(fxaaSample(uv + float2(1.0, 1.0) * texel).rgb);

    // Edge normal from the luma gradient: the difference of the two corner
    // pairs on each axis, which points across the edge rather than along it.
    float2 dir;
    dir.x = -((lumaNW + lumaNE) - (lumaSW + lumaSE));
    dir.y = ((lumaNW + lumaSW) - (lumaNE + lumaSE));

    // Short edges have a small gradient; the reduce term keeps the span from
    // growing without bound there (and from dividing by zero on a flat axis).
    const float dirReduce = max((lumaNW + lumaNE + lumaSW + lumaSE) * (0.25 * FXAA_REDUCE_MUL), FXAA_REDUCE_MIN);
    const float rcpDirMin = 1.0 / (min(abs(dir.x), abs(dir.y)) + dirReduce);
    dir = clamp(dir * rcpDirMin, float2(-FXAA_SPAN_MAX, -FXAA_SPAN_MAX), float2(FXAA_SPAN_MAX, FXAA_SPAN_MAX)) * texel;

    // Two taps near the centre are the crisp answer. The two wide taps say
    // whether the span still straddles one edge: if they land outside the
    // luma range, this is a thin feature and blending that far would smear it.
    const float3 rgbA = 0.5 * (fxaaSample(uv + dir * (1.0 / 3.0 - 0.5)).rgb +
                               fxaaSample(uv + dir * (2.0 / 3.0 - 0.5)).rgb);
    const float3 rgbB = rgbA * 0.5 + 0.25 * (fxaaSample(uv + dir * (0.0 / 3.0 - 0.5)).rgb +
                                             fxaaSample(uv + dir * (3.0 / 3.0 - 0.5)).rgb);

    const float lumaB = fxaaLuma(rgbB);
    if (lumaB < lumaMin || lumaB > lumaMax) {
        return float4(rgbA, center.a);
    }
    return float4(rgbB, center.a);
}
