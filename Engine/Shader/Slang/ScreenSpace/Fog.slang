#include "Common/Helper.slang"

// Distance fog at the BeforeBloom point: the finished 3D image (opaque +
// transparent composited), linear HDR, before bloom and before tonemapping.
//
// The fog term is a function of the distance from the camera to the surface,
// taken from the depth buffer. Two approximations are deliberate and are
// documented where they would otherwise look like bugs:
//
//  1. Transparent geometry usually does not write depth, so a transparent pixel
//     carries the depth of the opaque surface *behind* it. Fog therefore uses
//     the background distance for transparent surfaces: a window pane is fogged
//     by the air between the camera and the wall behind it, not by the air
//     between the camera and the pane.
//  2. The sky is not fogged. Pixels with no geometry carry the cleared depth
//     value (0.999999+ under this engine projection, perspectiveRH_ZO), so they
//     are skipped and the horizon keeps its sky. This assumes the skybox does
//     not write depth; a skybox that starts writing depth would be fogged like
//     any other surface.

struct VertexOutput
{
    float4 sv_position : SV_Position;
    float2 uv          : UV;
};

// Std140: int2 (8) + two floats (8) + float3 (16) + uint (4) + two floats (8), then the two
// mat4s on 16-byte boundaries. The order is the layout; the C++ side uses the
// hand-written mirror.
struct FrameData
{
    int2     screenResolution;
    float    density;
    float    startDistance;
    float3   fogColor;
    uint     reverseY;
    float    heightFalloff;
    float    baseHeight;
    float4x4 invProjectMat;
    float4x4 invViewMat;
};

[[vk::binding(0,0)]] ConstantBuffer<FrameData, Std140DataLayout> uFrame;

[[vk::binding(0,1)]] Sampler2D uTexSceneColor;
[[vk::binding(1,1)]] Sampler2D uTexDepth;

float2 getClipUV(float2 uv)
{
    float2 clipUV = uv;
    if (uFrame.reverseY != 0) {
        clipUV.y = 1.0 - clipUV.y;
    }
    return clipUV;
}

vec3 reconstructViewPos(float2 uv, float depth)
{
    float2 clipUV = getClipUV(uv);
    float2 ndcXY  = clipUV * 2.0 - 1.0;
    float4 clip   = float4(ndcXY, depth, 1.0);
    float4 view   = mul(uFrame.invProjectMat, clip);
    return view.xyz / max(view.w, 1e-6);
}

[shader("vertex")]
void vertMain(uint vertexId : SV_VertexID, out VertexOutput OUT)
{
    // Fullscreen triangle: no vertex buffer, the same three positions every
    // other screen-space pass in this engine uses.
    float2 pos;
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
    // The colour/depth attachments are sampled with the same unflipped
    // fullscreen triangle the other screen-space passes use; reverseY is
    // applied only when converting storage uv back to clip space.
    OUT.uv          = pos * 0.5 + 0.5;
}

[shader("fragment")]
void fragMain(in VertexOutput IN, out vec4 fragColor : SV_Target)
{
    float3 sceneColor = uTexSceneColor.Sample(IN.uv).rgb;

    const float depth = uTexDepth.Sample(IN.uv).r;
    // No geometry: sky. See the header note -- this is the cleared depth, and
    // skipping it is what keeps the horizon free of fog.
    if (depth >= 0.999999) {
        fragColor = vec4(sceneColor, 1.0);
        return;
    }

    const vec3  viewPos  = reconstructViewPos(IN.uv, depth);
    const float distance = length(viewPos);

    // Height is a *multiplier* on the density, not a second curve: the distance
    // term still decides how far the air reaches, and the height term decides how
    // thick it is where the ray is. Zero falloff multiplies by exactly 1, so a
    // distance-only configuration is bit-for-bit the F-01 image.
    //
    // Both ends of the ray, not an integral: the camera sits at view-space origin,
    // the surface at viewPos, and the profile between two heights a few metres
    // apart is near enough linear that a marching loop would buy nothing.
    const float3 cameraWorld  = mul(uFrame.invViewMat, float4(0.0, 0.0, 0.0, 1.0)).xyz;
    const float3 surfaceWorld = mul(uFrame.invViewMat, float4(viewPos, 1.0)).xyz;
    const float  cameraHeight  = exp(-uFrame.heightFalloff * max(0.0, cameraWorld.y - uFrame.baseHeight));
    const float  surfaceHeight = exp(-uFrame.heightFalloff * max(0.0, surfaceWorld.y - uFrame.baseHeight));
    const float  heightFactor  = uFrame.heightFalloff <= 0.0 ? 1.0 : 0.5 * (cameraHeight + surfaceHeight);

    // Same curve as fogAmount() in FogSettings.h: the two have to stay one
    // definition, and the C++ side is the one the tests pin.
    const float span = max(0.0, distance - uFrame.startDistance);
    const float tau  = span * (uFrame.density * heightFactor);
    const float fog  = saturate(1.0 - exp(-(tau * tau)));

    fragColor = vec4(lerp(sceneColor, uFrame.fogColor, fog), 1.0);
}