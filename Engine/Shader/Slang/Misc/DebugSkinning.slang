#include "DeferredRender/Types.slang"

/**
this pass maybe be merge to origin shader, because calculate the pos will cost more performance, even if in editor?
*/

struct VertexInput
{
    [[vk::location(0)]] float3 pos : POSITION;
    [[vk::location(4)]] vector<int32_t, MAX_BONE_WEIGHT_PER_VERTEX> boneIDs : BONE_IDS;
    [[vk::location(5)]] vector<float, MAX_BONE_WEIGHT_PER_VERTEX> weights : WEIGHTS;
};

struct VertexOutput
{
    float4 clipPos : SV_Position;
    [[vk::location(0)]] vector<int32_t, MAX_BONE_WEIGHT_PER_VERTEX> boneIDs : BONE_IDS;
    [[vk::location(1)]] vector<float, MAX_BONE_WEIGHT_PER_VERTEX> weights : WEIGHTS;
};

// projection+view+model+pickingBone is 208 bytes, and the push-constant budget
// bounds the RANGE (128 B is the Vulkan 1.0 floor). The vertex stage only ever used
// the product.
struct PushConstants
{
    float4x4 mvp;
    int32_t  pickingBone;
};

[[vk::push_constant]] PushConstants pc;

[shader("vertex")]
void vertMain(in VertexInput IN, out VertexOutput OUT)
{
    OUT.clipPos     = mul(pc.mvp, float4(IN.pos, 1.0));
    OUT.boneIDs     = IN.boneIDs;
    OUT.weights     = IN.weights;
}

[shader("fragment")]
void fragMain(in VertexOutput IN, out float4 color : SV_Target)
{
    color = float4(0.0, 0.0, 0.0, 0.0);

    for (uint32_t index = 0; index < MAX_BONE_WEIGHT_PER_VERTEX; ++index)
    {
        if (IN.boneIDs[index] != pc.pickingBone) {
            continue;
        }

        float weight = saturate(IN.weights[index]);
        if (weight >= 0.7) {
            color = RED * weight;
        }
        else if (weight >= 0.4) {
            color = GREEN * weight;
        }
        else {
            color = BLUE * weight;
        }
        return;
    }
}
