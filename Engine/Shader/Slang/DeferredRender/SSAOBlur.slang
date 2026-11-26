#include "Common/Helper.slang"
#include "Common/ScreenSpace.slang"

struct VertexOutput
{
    float4 sv_position : SV_Position;
    float2 uv          : UV;
};

struct PushConstants
{
    float2 texelSize; // 1 / AO target extent
};

[[vk::push_constant]] PushConstants uPush;

// The sampling pass' set: binding 0 is the AO image it just produced, bindings
// 1..3 are its G-buffer inputs.
[[vk::binding(0,1)]] Sampler2D uTexAO;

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
    // Storage row 0 is the top row and clip +y points up (engine NDC), so v is derived
    // downward: v = 0 addresses the first row for a clip position at the top.
    OUT.uv          = screenUVFromClipPos(pos);
}

[shader("fragment")]
void fragMain(in VertexOutput IN, out vec4 fragColor : SV_Target)
{
    // 4x4 box over the occlusion factor, centred on the pixel: the taps sit at
    // +-0.5 and +-1.5 texels, so no AO is shifted by half a texel.
    float ao = 0.0;
    [unroll]
    for (int y = 0; y < 4; ++y) {
        [unroll]
        for (int x = 0; x < 4; ++x) {
            float2 offset = (float2(x, y) - 1.5) * uPush.texelSize;
            ao += uTexAO.Sample(IN.uv + offset).r;
        }
    }

    ao        = saturate(ao * (1.0 / 16.0));
    fragColor = vec4(ao, ao, ao, 1.0);
}
