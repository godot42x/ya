// Test subject for the GLSL generator: a textured full-screen triangle.
//
// Same shape as RhiTriangle, plus ONE combined image sampler and ONE varying, so the
// generator's combined-sampler naming and location-based varying rename both have
// something to act on. No uniform block and no push constant, so a failure here is a
// failure of the generator rather than of a capability the backend lacks.
//
// The image and the sampler share (set 0, binding 0) on purpose: Vulkan keeps them as two
// objects and GL/ES has one combined sampler, so the pair is what forces the generator to
// build combined samplers instead of emitting two declarations.

struct VSOutput
{
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

[[vk::binding(0, 0)]] Texture2D<float4> inputTexture;
[[vk::binding(0, 0)]] SamplerState inputSampler;

[shader("vertex")]
VSOutput vertMain(uint vertexId : SV_VertexID)
{
    float2 uv = float2((vertexId << 1) & 2, vertexId & 2);
    VSOutput output;
    output.position = float4(uv * 2.0 - 1.0, 0.0, 1.0);
    output.uv = uv;
    return output;
}

[shader("fragment")]
float4 fragMain(VSOutput input) : SV_Target
{
    return inputTexture.Sample(inputSampler, input.uv);
}
