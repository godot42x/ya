// Refusal subject: a storage buffer. The GL backend's pipeline is compatible-only
// (no SSBO), so the generator must refuse this module by name instead of emitting a
// GLSL shader that silently drops the binding.

[[vk::binding(0, 0)]] RWStructuredBuffer<float4> outBuffer;

[shader("fragment")]
float4 fragMain() : SV_Target
{
    outBuffer[0] = float4(1.0, 0.0, 0.0, 1.0);
    return float4(0.0, 1.0, 0.0, 1.0);
}
