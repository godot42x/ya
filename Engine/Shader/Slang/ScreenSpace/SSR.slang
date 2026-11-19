#include "Common/Helper.slang"

// Screen-space reflection (SSR): reads the lit View colour, the GBuffer normal
// and the depth, marches a reflection ray in view space against the depth
// buffer, and blends the hit colour back over the pixel.
//
// This is deliberately a simple SSR (fixed step count, no temporal reuse, no
// roughness cone): its job is to be a real screen-space effect at the
// AfterLighting point, not to be production quality. A production SSR would
// replace the loop below and keep the same binding contract.
//
// The pass samples the lit View colour and writes its own transient reflection
// image, which it hands back as the new colour stream. Sampling the very image
// a pass renders to has no legal single-pass layout, so the replacement image is
// what keeps the read and the write in different versions of the stream.

struct VertexOutput
{
    float4 sv_position : SV_Position;
    float2 uv          : UV;
};

struct FrameData
{
    int2     screenResolution;
    float    maxDistance;
    float    thickness;
    float    intensity;
    uint     stepCount;
    uint     reverseY;
    float    fadeEdge;
    uint     hasSurface;
    float    minStartOffset;       // 最小起始偏移，避免自反射
    uint     allowOffscreenRays;   // 是否允许屏幕外ray继续marching
    uint     hasNormal;            // 0 = 无 normal 附件（Forward）：从深度重建
    float4x4 projectMat;
    float4x4 invProjectMat;
    float4x4 viewMat;
};

[[vk::binding(0,0)]] ConstantBuffer<FrameData, Std140DataLayout> uFrame;

[[vk::binding(0,1)]] Sampler2D uTexSceneColor; // the lit View colour
[[vk::binding(1,1)]] Sampler2D uTexNormal;     // RT1: (worldNormal.xyz, ao)
[[vk::binding(2,1)]] Sampler2D uTexDepth;      // GBuffer depth
[[vk::binding(3,1)]] Sampler2D uTexSurface;    // RT0: (position.xyz, roughness)

float2 getClipUV(float2 uv)
{
    float2 clipUV = uv;
    if (uFrame.reverseY != 0) {
        clipUV.y = 1.0 - clipUV.y;
    }
    return clipUV;
}

float2 viewPosToUV(float3 viewPos)
{
    float4 clip = mul(uFrame.projectMat, float4(viewPos, 1.0));
    if (abs(clip.w) < 1e-6) {
        return float2(-1.0, -1.0);
    }
    float2 uv = (clip.xy / clip.w) * 0.5 + 0.5;
    if (uFrame.reverseY != 0) {
        uv.y = 1.0 - uv.y;
    }
    return uv;
}

vec3 reconstructViewPos(float2 uv, float depth)
{
    float2 clipUV = getClipUV(uv);
    float2 ndcXY  = clipUV * 2.0 - 1.0;
    float4 clip   = float4(ndcXY, depth, 1.0);
    float4 view   = mul(uFrame.invProjectMat, clip);
    return view.xyz / max(view.w, 1e-6);
}

/// View-space normal from the depth buffer alone.
///
/// A pipeline that writes no normal attachment (Forward) still binds a stand-in
/// texture, so the reflection axis has to come out of the depth gradient. The
/// taps are neighbour view positions; their cross product is already a
/// view-space normal, which is the only thing the mirror direction needs --
/// no inverse view matrix involved.
vec3 reconstructViewNormal(float2 uv, vec3 viewPos)
{
    float2 texel = 1.0 / max(float2(uFrame.screenResolution), float2(1.0));

    // Stay one texel inside the buffer: a tap on the border reads outside the
    // View and returns depth 0, which would tilt the normal into nonsense.
    float2 uvL = clamp(uv - float2(texel.x, 0.0), float2(0.0), float2(1.0));
    float2 uvR = clamp(uv + float2(texel.x, 0.0), float2(0.0), float2(1.0));
    float2 uvD = clamp(uv - float2(0.0, texel.y), float2(0.0), float2(1.0));
    float2 uvU = clamp(uv + float2(0.0, texel.y), float2(0.0), float2(1.0));

    vec3 posL = reconstructViewPos(uvL, uTexDepth.Sample(uvL).r);
    vec3 posR = reconstructViewPos(uvR, uTexDepth.Sample(uvR).r);
    vec3 posD = reconstructViewPos(uvD, uTexDepth.Sample(uvD).r);
    vec3 posU = reconstructViewPos(uvU, uTexDepth.Sample(uvU).r);

    vec3 normal = cross(posR - posL, posU - posD);

    // A visible surface always faces the eye, and in view space the eye sits at
    // the origin. Depth gradients cannot tell front from back on their own, and
    // a flipped axis mirrors the whole reflection, so orient towards the camera.
    if (dot(normal, -viewPos) < 0.0) {
        normal = -normal;
    }
    return normalize(normal);
}

[shader("vertex")]
void vertMain(uint vertexId : SV_VertexID, out VertexOutput OUT)
{
    vec2 pos;
    if (vertexId == 0) {
        pos = vec2(-1.0, -1.0);
    }
    else if (vertexId == 1) {
        pos = vec2(3.0, -1.0);
    }
    else {
        pos = vec2(-1.0, 3.0);
    }

    OUT.sv_position = vec4(pos, 0.0, 1.0);
    OUT.uv          = pos * 0.5 + 0.5;
}

[shader("fragment")]
void fragMain(in VertexOutput IN, out vec4 fragColor : SV_Target)
{
    float3 sceneColor = uTexSceneColor.Sample(IN.uv).rgb;

    float depth = uTexDepth.Sample(IN.uv).r;
    // No geometry here (background): nothing to reflect from.
    if (depth >= 0.999999) {
        fragColor = vec4(sceneColor, 1.0);
        return;
    }

    vec3 viewPos = reconstructViewPos(IN.uv, depth);

    // Two sources for the reflection axis: the G-buffer world normal when the
    // pipeline writes one, otherwise the geometric normal off the depth buffer.
    vec3 viewNormal;
    if (uFrame.hasNormal != 0u) {
        float3 worldNormal = normalize(uTexNormal.Sample(IN.uv).xyz);
        if (length(worldNormal) < 0.0001) {
            fragColor = vec4(sceneColor, 1.0);
            return;
        }
        viewNormal = mul((float3x3)uFrame.viewMat, worldNormal);
    }
    else {
        viewNormal = reconstructViewNormal(IN.uv, viewPos);
    }
    viewNormal = normalize(viewNormal);

    // View-space eye ray and its mirror about the surface normal.
    vec3 viewDir    = normalize(viewPos);
    vec3 reflectDir = normalize(reflect(viewDir, viewNormal));

    // View space looks down -Z (lookAtRH / perspectiveRH_ZO), so a reflection
    // that can be marched in screen space goes *away* from the camera and has
    // z < 0. A ray pointing back at the camera leaves the visible region.
    if (reflectDir.z >= 0.0) {
        fragColor = vec4(sceneColor, 1.0);
        return;
    }

    float stepLen  = uFrame.maxDistance / max(float(uFrame.stepCount), 1.0);
    float2 hitUV   = float2(-1.0, -1.0);
    float  hitFade = 0.0;
    const float stepCountF = max(float(uFrame.stepCount), 1.0);

    // A hit is a *crossing*: the previous step was still in front of the scene
    // surface (delta < 0) and this one is behind it (delta >= 0). Testing the
    // sign alone instead accepts the starting surface itself at the first step,
    // which is what made the effect reflect its own neighbourhood.
    float prevDelta = 0.0;
    float prevT     = 0.0;

    for (uint i = 1u; i <= uFrame.stepCount; ++i) {
        // Quadratic growth along the ray. A uniform step spends as much distance
        // far from the surface as it does right next to it, so on a curved
        // reflector the hit/no-hit boundary lands in concentric bands -- that is
        // the ring artifact. Growing the step with distance keeps the near field,
        // which is the part of the reflection that actually reads, densely sampled.
        const float u = float(i) / stepCountF;
        const float t = uFrame.minStartOffset +
                        (uFrame.maxDistance - uFrame.minStartOffset) * u * u;
        float3 samplePos = viewPos + reflectDir * t;

        float2 uv = viewPosToUV(samplePos);
        if (uFrame.allowOffscreenRays == 0u) {
            if (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0) {
                break;
            }
        }
        // 即使允许屏幕外rays，也需要检查采样时是否在有效范围内
        bool validUV = (uv.x >= 0.0 && uv.x <= 1.0 && uv.y >= 0.0 && uv.y <= 1.0);
        if (!validUV) {
            continue;
        }

        float sceneDepth = uTexDepth.Sample(uv).r;
        if (sceneDepth >= 0.999999) {
            continue;
        }

        vec3 scenePos = reconstructViewPos(uv, sceneDepth);
        // View z grows towards the camera, so a surface is behind the ray when
        // the ray's z is smaller (SSAO's occlusion test reads the same relation).
        const float delta = scenePos.z - samplePos.z;
        // The tolerance follows the step that was actually taken, not the average.
        if (prevDelta < 0.0 && delta >= 0.0 && delta <= max(uFrame.thickness, t - prevT)) {
            // Refine the crossing by bisection. A fixed-step march snaps every
            // hit to a step boundary, which is what the banding in the
            // reflection comes from.
            float3 lo = viewPos + reflectDir * prevT;
            float3 hi = samplePos;
            hitUV     = uv;
            for (uint refine = 0u; refine < 6u; ++refine) {
                const float3 mid   = 0.5 * (lo + hi);
                const float2 midUV = viewPosToUV(mid);
                if (midUV.x < 0.0 || midUV.x > 1.0 || midUV.y < 0.0 || midUV.y > 1.0) {
                    break;
                }
                const float midDepth = uTexDepth.Sample(midUV).r;
                if (midDepth >= 0.999999) {
                    lo = mid;
                    continue;
                }
                const vec3 midPos = reconstructViewPos(midUV, midDepth);
                if (midPos.z - mid.z >= 0.0) {
                    hi  = mid;
                    hitUV = midUV;
                }
                else {
                    lo = mid;
                }
            }
            hitFade = 1.0 - float(i) / float(uFrame.stepCount);
            break;
        }
        prevDelta = delta;
        prevT     = t;
    }

    float3 result = sceneColor;
    if (hitUV.x >= 0.0) {
        float3 reflection = uTexSceneColor.Sample(hitUV).rgb;

        // Fade the reflection at the screen border so a hit near the edge does
        // not pop.
        float2 edge     = min(hitUV, 1.0 - hitUV);
        float  edgeFade = saturate(min(edge.x, edge.y) / max(uFrame.fadeEdge, 1e-4));

        // Fresnel: reflections are strongest at grazing angles.
        float3 viewDirW = normalize(-viewPos);
        float  fresnel  = pow(1.0 - saturate(dot(viewNormal, viewDirW)), 5.0);
        fresnel         = lerp(0.05, 1.0, fresnel);

        // Roughness rides RT0.a. A rough surface scatters what it reflects, so
        // attenuate the mirror instead of painting one on it; with no surface
        // attachment the effect assumes a mid-rough material.
        const float roughness = uFrame.hasSurface != 0u ? saturate(uTexSurface.Sample(IN.uv).a) : 0.5;
        const float gloss     = pow(1.0 - roughness, 2.0);

        float weight = saturate(uFrame.intensity * fresnel * gloss * hitFade * edgeFade);
        result       = lerp(sceneColor, reflection, weight);
    }

    fragColor = vec4(result, 1.0);
}
