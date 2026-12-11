#include "Common/ScreenSpace.slang"

struct VertexOutput
{
    float4 sv_position : SV_Position;
    float2 uv          : UV;
};

struct FrameData
{
    int2     screenResolution;
    // World units, with no screen-space lower bound: at grazing angles the kernel
    // projects below a pixel, so a distant surface reports itself unoccluded. That
    // is a recorded limitation of this kernel (see .agents/plan/ssao-occlusion-quality.md),
    // not something to tune away by raising the radius.
    float    radius;
    float    bias;
    float    power;
    float    intensity;
    float4x4 projectMat;
    float4x4 invProjectMat;
    float4x4 viewMat;
};

[[vk::binding(0,0)]] ConstantBuffer<FrameData, Std140DataLayout> uFrame;

// Binding 0 of this set carries the AO image this pass produces: the blur pass
// samples it to remove this kernel's rotation noise (see SSAOBlur.slang). The
// G-buffer albedo that used to sit there was never sampled here, and the set has
// to stay at four descriptors because its per-View allocation is sized from the
// binding count its caller states.
[[vk::binding(1,1)]] Sampler2D uTexRT1;   // RT1: (worldNormal.xyz, ao/reflectRatio)
[[vk::binding(2,1)]] Sampler2D uTexDepth; // GBuffer depth
[[vk::binding(3,1)]] Sampler2D uTexNoise; // 4x4 tangent rotation noise

static const int SSAO_KERNEL_SIZE = 32;

float rand(float n)
{
    return fract(sin(n) * 43758.5453123);
}

vec3 hemisphereSample(int index)
{
    float fi       = float(index);
    float random0  = rand(fi * 12.9898 + 78.233);
    float random1  = rand(fi * 39.3467 + 11.135);
    float phi      = random0 * 2.0 * PI;
    float cosTheta = random1;
    float sinTheta = sqrt(max(0.0, 1.0 - cosTheta * cosTheta));

    vec3 sampleDir = vec3(cos(phi) * sinTheta, sin(phi) * sinTheta, cosTheta);
    float scale    = fi / float(SSAO_KERNEL_SIZE);
    scale          = lerp(0.1, 1.0, scale * scale);
    return sampleDir * scale;
}

vec3 reconstructViewPos(float2 uv, float depth)
{
    return viewPositionFromStorageUV(uv, depth, uFrame.invProjectMat);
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
    // One screen-space convention for the whole tree: these fullscreen passes take
    // uv from the clip position with no y flip, the same way SSR and Fog do. The
    // lighting pass reads the G-buffer through the fullscreen quad, whose uv also
    // runs bottom-up, so a flip here would sample a mirrored neighbourhood and draw
    // the occlusion on the wrong side of every object.
    OUT.uv          = screenUVFromClipPos(pos);
}

[shader("fragment")]
void fragMain(in VertexOutput IN, out vec4 fragColor : SV_Target)
{
    vec3 worldNormal = normalize(uTexRT1.Sample(IN.uv).xyz);
    float depth      = uTexDepth.Sample(IN.uv).r;

    if (length(worldNormal) < 0.0001 || depth >= 0.999999) {
        fragColor = vec4(1.0, 1.0, 1.0, 1.0);
        return;
    }

    vec3 viewPos    = reconstructViewPos(IN.uv, depth);
    vec3 viewNormal = normalize(mul((float3x3)uFrame.viewMat, worldNormal));

    // The geometric tangent plane under this pixel, from the reconstructed positions
    // of four neighbours two texels out. Adjacent-texel derivatives were not enough:
    // at a grazing angle the two difference vectors are nearly parallel, so depth
    // quantisation tilts the plane, and a tilted plane turns in-plane samples into
    // height. Two texels halve that error; four taps keep the result centred.
    float2 texel     = 1.0 / float2(uFrame.screenResolution);
    vec3   posLeft   = reconstructViewPos(IN.uv - float2(texel.x * 2.0, 0.0), uTexDepth.Sample(IN.uv - float2(texel.x * 2.0, 0.0)).r);
    vec3   posRight  = reconstructViewPos(IN.uv + float2(texel.x * 2.0, 0.0), uTexDepth.Sample(IN.uv + float2(texel.x * 2.0, 0.0)).r);
    vec3   posUp     = reconstructViewPos(IN.uv + float2(0.0, texel.y * 2.0), uTexDepth.Sample(IN.uv + float2(0.0, texel.y * 2.0)).r);
    vec3   posDown   = reconstructViewPos(IN.uv - float2(0.0, texel.y * 2.0), uTexDepth.Sample(IN.uv - float2(0.0, texel.y * 2.0)).r);
    vec3   planeNormal = normalize(cross(posRight - posLeft, posUp - posDown));
    if (dot(planeNormal, viewPos) > 0.0) {
        planeNormal = -planeNormal;   // face the camera: +z points at it in RH view space
    }

    float2 noiseScale = float2(float(uFrame.screenResolution.x), float(uFrame.screenResolution.y)) / 4.0;
    vec3 randomVec    = normalize(uTexNoise.Sample(IN.uv * noiseScale).xyz * 2.0 - 1.0);

    vec3 tangent   = normalize(randomVec - viewNormal * dot(randomVec, viewNormal));
    vec3 bitangent = cross(viewNormal, tangent);
    float3x3 tbn   = float3x3(tangent, bitangent, viewNormal);

    float occlusion = 0.0;
    for (int i = 0; i < SSAO_KERNEL_SIZE; ++i) {
        vec3 sampleOffsetVS = mul(tbn, hemisphereSample(i)) * uFrame.radius;
        vec3 samplePosVS    = viewPos + sampleOffsetVS;

        float4 clipPos = mul(uFrame.projectMat, vec4(samplePosVS, 1.0));
        if (abs(clipPos.w) < 1e-6) {
            continue;
        }

        vec3 ndc      = clipPos.xyz / clipPos.w;
        // An ndc from projectMat has +y up, but IN.uv is a storage uv (v = 0 is the
        // top row), so projecting onto the screen crosses that axis -- the same
        // conversion SSR applies to a marched view position. Dropping it read the
        // depth of the row mirrored about the screen centre and reconstructed that
        // depth along this pixel's ray; only the rows next to the centre landed
        // near the sample, so AO survived as a band there and read 1.0 elsewhere.
        vec2 sampleUV = storageUVFromClipPos(ndc.xy);
        if (sampleUV.x < 0.0 || sampleUV.x > 1.0 || sampleUV.y < 0.0 || sampleUV.y > 1.0) {
            continue;
        }

        float sampleDepth = uTexDepth.Sample(sampleUV).r;
        if (sampleDepth >= 0.999999) {
            continue;
        }

        vec3 actualSampleVS = reconstructViewPos(sampleUV, sampleDepth);

        // The occluder test is measured along the surface normal, not along view z.
        // A z test swings with the viewing angle: on a floor seen at a grazing angle
        // its own in-plane neighbourhood projects towards the camera, reads nearer
        // than the kernel point, and reports half the kernel blocked -- a band that
        // follows the screen because view-z is a function of the screen row alone.
        // Height above the tangent plane measures 0 for a locally flat surface at
        // every angle, and stays positive for geometry that really does stand on it.
        //
        // The tangent plane comes from the depth buffer, not from the G-buffer
        // normal: that one carries the material's normal map, so on a flat floor a
        // bumpy map tilts it and every in-plane sample reads as height, which darkens
        // the whole surface instead of the creases.
        float3 toSample         = actualSampleVS - viewPos;
        float  heightAbovePlane = dot(toSample, planeNormal);
        float  rangeCheck       = smoothstep(0.0, 1.0, uFrame.radius / max(length(toSample), 1e-4));
        float  blocked          = heightAbovePlane > uFrame.bias ? 1.0 : 0.0;
        occlusion              += blocked * rangeCheck;
    }

    float ao = 1.0 - occlusion / float(SSAO_KERNEL_SIZE);
    ao       = pow(saturate(ao), max(uFrame.power, 0.001));
    ao       = saturate(1.0 - (1.0 - ao) * max(uFrame.intensity, 0.0));
    fragColor = vec4(ao, ao, ao, 1.0);
}
