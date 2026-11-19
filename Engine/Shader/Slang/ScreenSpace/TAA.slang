#include "Common/Helper.slang"

// Temporal anti-aliasing (TAA) resolve.
//
// One full-screen pass per View per frame. The scene colour it samples was
// rasterized with this frame's camera jitter (Halton, sub-pixel), and the depth
// buffer it samples was written by the same jittered projection, so "which
// world point did this pixel actually cover" is answered by unprojecting the
// jittered matrix rather than by assuming a pixel centre.
//
// The pass writes its answer into the *history* image of the next frame, so the
// image it renders and the image the next frame samples are the same pixels --
// that is what makes the ping-pong a pure exchange instead of a copy.
//
// What it deliberately is not (v1): there are no per-object motion vectors. The
// reprojection below is camera-only, so a moving surface is either rejected by
// the depth test (it loses temporal accumulation) or, when it moves slowly
// enough to pass, resampled from a slightly wrong place (it ghosts a little).
// Per-object/skeletal motion is the v2 of this effect.
//
// Two debug outputs are declared unconditionally and written unconditionally.
// The pipeline that only wants the colour declares one attachment, and Vulkan
// discards the extra output; the debug pipeline declares three and the values
// become visible images (history weight / velocity length).

struct VertexOutput
{
    float4 sv_position : SV_Position;
    float2 uv          : UV;
};

struct FrameData
{
    int2     screenResolution;
    float    historyBlend;      // weight the resolved history keeps (0 = current only)
    float    varianceClipGamma; // how many standard deviations the history may keep
    uint     historyValid;      // 0 = the history image holds nothing temporally coherent
    uint     reverseY;          // the colour/depth streams were rasterized with the engine flip
    uint     frameIndex;        // host tick this frame resolves; diagnostics only
    float    velocityDebugScale; // pixels-per-frame -> 0..1 for the debug output
    float4   cameraPosition;
    // Inverse of *this* frame's (jittered) view-projection: depth -> world.
    float4x4 currentInvViewProjection;
    // The previous frame's (jittered) view-projection: world -> last screen.
    float4x4 previousViewProjection;
};

[[vk::binding(0,0)]] ConstantBuffer<FrameData, Std140DataLayout> uFrame;

[[vk::binding(0,1)]] Sampler2D uTexSceneColor; // this frame's jittered 3D colour
[[vk::binding(1,1)]] Sampler2D uTexDepth;      // the depth written by the same projection
[[vk::binding(2,1)]] Sampler2D uTexHistory;    // the last resolved image

/// The engine's render targets are stored "row 0 = top" while clip +y points
/// up, so a pass that converts between clip space and storage flips y exactly
/// when the rasterizer did. One flag, one place (see the pipeline's
/// `bColorStreamVerticallyFlipped`).
float2 flipIfNeeded(float2 uv)
{
    return uFrame.reverseY != 0 ? float2(uv.x, 1.0 - uv.y) : uv;
}

/// Depth + storage uv -> world position, through this frame's jittered matrix.
float3 reconstructWorld(float2 uv, float depth)
{
    float2 clipUV = flipIfNeeded(uv);
    float2 ndc    = clipUV * 2.0 - 1.0;
    float4 world  = mul(uFrame.currentInvViewProjection, float4(ndc, depth, 1.0));
    float  w      = abs(world.w) < 1e-6 ? 1e-6 : world.w;
    return world.xyz / w;
}

/// World position -> last frame's storage uv, or (-1,-1) when it is behind the
/// previous camera.
float2 projectToPrevious(float3 worldPos)
{
    float4 clip = mul(uFrame.previousViewProjection, float4(worldPos, 1.0));
    if (abs(clip.w) < 1e-6 || clip.w < 0.0) {
        return float2(-1.0, -1.0);
    }
    float2 ndc = clip.xy / clip.w;
    return flipIfNeeded(ndc * 0.5 + 0.5);
}

[shader("vertex")]
void vertMain(uint vertexId : SV_VertexID, out VertexOutput OUT)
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

    OUT.sv_position = float4(pos, 0.0, 1.0);
    // Same orientation as the finalize and fog passes: the attachments are
    // sampled with an unflipped fullscreen triangle; reverseY is only applied
    // when converting storage uv back to clip space.
    OUT.uv = pos * 0.5 + 0.5;
}

[shader("fragment")]
void fragMain(in VertexOutput IN,
              out float4 fragColor : SV_Target0,
              out float4 debugWeight : SV_Target1,
              out float4 debugVelocity : SV_Target2)
{
    const float2 uv      = IN.uv;
    const float2 texel   = 1.0 / max(float2(uFrame.screenResolution), float2(1.0));
    const float  depth   = uTexDepth.Sample(uv).r;
    const float3 current = uTexSceneColor.Sample(uv).rgb;

    // ── Neighbourhood statistics of the current frame ───────────────────
    // The history is only allowed to keep what the current frame's own
    // neighbourhood could have produced. Variance clipping (mean +- gamma *
    // sigma) is what stops a bright/dark sub-pixel feature from being smeared
    // into its surroundings over many frames; the min/max clamp backstops it on
    // sample densities where sigma is tiny.
    float3 sum   = float3(0.0, 0.0, 0.0);
    float3 sumSq = float3(0.0, 0.0, 0.0);
    float3 lo    = current;
    float3 hi    = current;
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            float2 tapUV = clamp(uv + float2(float(x), float(y)) * texel, float2(0.0), float2(1.0));
            float3 tap   = uTexSceneColor.Sample(tapUV).rgb;
            sum   += tap;
            sumSq += tap * tap;
            lo     = min(lo, tap);
            hi     = max(hi, tap);
        }
    }
    const float3 mean     = sum / 9.0;
    const float3 variance = max(sumSq / 9.0 - mean * mean, float3(0.0, 0.0, 0.0));
    const float3 sigma    = sqrt(variance);
    const float  gamma    = max(uFrame.varianceClipGamma, 0.0);
    lo = max(lo, mean - gamma * sigma);
    hi = min(hi, mean + gamma * sigma);

    // ── Reprojection + disocclusion ─────────────────────────────────────
    float3 worldPos   = reconstructWorld(uv, depth);
    float2 prevUV     = uv;
    float  velocityPx = 0.0;
    bool   reuse      = uFrame.historyValid != 0;

    if (reuse) {
        // The reprojection is computed even for pixels whose history is about to
        // be rejected: the velocity debug output is a measurement of where this
        // pixel came from, and a rejected pixel still came from somewhere.
        prevUV     = projectToPrevious(worldPos);
        velocityPx = length((prevUV - uv) * float2(uFrame.screenResolution));
        // One texel of margin: a bilinear tap that leaves the image returns the
        // border texel, which would smear the opposite edge into this one.
        const bool bInside = prevUV.x >= texel.x * 0.5 && prevUV.x <= 1.0 - texel.x * 0.5 &&
                             prevUV.y >= texel.y * 0.5 && prevUV.y <= 1.0 - texel.y * 0.5;
        if (!bInside) {
            reuse = false;
        }
        else {
            // Disocclusion: the surface the previous frame would have shown at
            // this pixel is not the surface this pixel now has. There are no
            // per-object velocities, so "the same surface" is measured on the
            // current frame's depth at both places -- a camera-only reprojection
            // has no error on static geometry, so a real disagreement is the
            // geometry moving or the pixel being newly uncovered.
            const float prevDepth = uTexDepth.Sample(prevUV).r;
            const float3 prevWorld = reconstructWorld(prevUV, prevDepth);
            const float  distNow   = length(worldPos - uFrame.cameraPosition.xyz);
            const float  distPrev  = length(prevWorld - uFrame.cameraPosition.xyz);
            // Relative, because depth is reconstructed from a projection: the
            // farther the surface, the coarser the same depth bit is.
            const float  tolerance = max(0.02, 0.01 * distNow);
            if (abs(distPrev - distNow) > tolerance) {
                reuse = false;
            }
        }
    }

    float3 resolved = current;
    float  weight   = 0.0;
    if (reuse) {
        float3 history = uTexHistory.Sample(prevUV).rgb;
        // Clip after the statistics: both bounds come from the current frame,
        // so the history can never contribute a colour this frame could not
        // have had.
        history = clamp(clamp(history, mean - gamma * sigma, mean + gamma * sigma), lo, hi);
        weight  = saturate(uFrame.historyBlend);
        resolved = lerp(current, history, weight);
    }

    fragColor       = float4(resolved, 1.0);
    debugWeight     = float4(weight, weight, weight, 1.0);
    // Pixels-per-frame scaled so a 60 Hz pan is legible instead of white; the
    // scale is a frame constant so the slot label and the shader cannot drift.
    const float velocityView = saturate(velocityPx * uFrame.velocityDebugScale);
    debugVelocity   = float4(velocityView, velocityView, velocityView, 1.0);
}