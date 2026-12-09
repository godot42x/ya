// Minimal subject for the per-draw dynamic-offset question: one constant block read straight
// into the fragment colour, so the pixels say which slot the draw addressed. It carries no
// vertex buffer (SV_VertexID), no sampled image and no push constant, so the ONLY state that
// can change the colour between two draws is the dynamic offset the bind supplies.

struct TintParams
{
    float4 tint;
};

[[vk::binding(0, 0)]]
ConstantBuffer<TintParams, Std140DataLayout> uParams;

struct VSOutput
{
    float4 position : SV_Position;
};

[shader("vertex")]
VSOutput vertMain(uint vertexId : SV_VertexID)
{
    // One triangle that covers the whole target, so a sample inside either scissor half is
    // inside the geometry and the pixel can only be the colour the bound slot holds.
    float2 corner = vertexId == 0 ? float2(-1.0, -1.0)
                  : vertexId == 1 ? float2( 3.0, -1.0)
                                  : float2(-1.0,  3.0);
    VSOutput output;
    output.position = float4(corner, 0.0, 1.0);
    return output;
}

[shader("fragment")]
float4 fragMain(VSOutput input) : SV_Target
{
    (void)input;
    return uParams.tint;
}