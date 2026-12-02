// One normal line per mesh vertex, expanded in the vertex shader.
//
// The mesh vertex buffer is bound with an instance input rate, so instance i
// reads vertex i: SV_VertexID 0 emits the vertex itself, 1 emits the tip one
// line-length along the (skinned) normal. Two vertices per instance, one
// instance per mesh vertex, LineList topology -- no geometry shader, no CPU
// copy of the mesh, no per-frame upload.

#include "Common/Helper.slang"
#include "Common/Skinning.slang"

#ifndef ENABLE_SKINNING
    #define ENABLE_SKINNING 0
#endif
#ifndef SKINNING_SET_INDEX
    #define SKINNING_SET_INDEX 3
#endif

struct FrameData
{
    float4x4 viewProj;
};

[[vk::binding(0, 0)]] ConstantBuffer<FrameData, Std140DataLayout> uFrame;

struct PushConstants
{
    float4x4 modelMat;
    int      skinningPaletteIndex;
    /// World-space line length, already scaled so the line holds a fixed fraction
    /// of the viewport height at any distance.
    float    lineLength;
    /// bit0: colour by normal direction (RGB encode); clear = monochrome.
    uint     flags;
    float4   monoColor;
};

[[vk::push_constant]] PushConstants pc;

struct VertexInput
{
    [[vk::location(0)]] float3 position : POSITION;
    [[vk::location(2)]] float3 normal   : NORMAL;
    YA_SKINNING_VERTEX_FIELDS
};

struct VertexOutput
{
    float4 sv_position : SV_Position;
    [[vk::location(0)]] float4 color : COLOR;
};

inline float3 encodeNormalColor(float3 n)
{
    return clamp(n * 0.5 + 0.5, 0.0, 1.0);
}

[shader("vertex")]
VertexOutput vertMain(VertexInput input, uint vertexId : SV_VertexID)
{
    VertexOutput output;

    float3 localPos    = input.position;
    float3 localNormal = input.normal;
#if ENABLE_SKINNING
    const SkinningResult skin = applySkinning(input.position,
                                              input.normal,
                                              float3(0.0),
                                              pc.skinningPaletteIndex,
                                              input.boneIDs,
                                              input.weights);
    localPos    = skin.localPos.xyz;
    localNormal = skin.localNormal;
#endif

    const float3 worldPos = mul(pc.modelMat, float4(localPos, 1.0)).xyz;
    // Inverse transpose: a stretched mesh must not skew its normals.
    const float3x3 normalMatrix = transpose(inverse((float3x3)pc.modelMat));
    const float3   worldNormal  = normalize(mul(normalMatrix, localNormal));

    const float3 tip = worldPos + worldNormal * pc.lineLength;
    output.sv_position = mul(uFrame.viewProj, float4(vertexId == 0u ? worldPos : tip, 1.0));

    const bool bColorByNormal = (pc.flags & 1u) != 0u;
    output.color = bColorByNormal ? float4(encodeNormalColor(worldNormal), 1.0) : pc.monoColor;
    return output;
}

[shader("fragment")]
float4 fragMain(VertexOutput input) : SV_Target
{
    return input.color;
}
