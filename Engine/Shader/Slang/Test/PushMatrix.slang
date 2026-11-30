// A matrix push constant whose translation is what the test reads: the GL uploader must keep
// the recorder's column-major bytes, not transpose them again for a RowMajor SPIR-V decoration.
struct PushValues
{
    float4x4 model;
};

[[vk::push_constant]] PushValues pc;

struct VSOutput
{
    float4 position : SV_Position;
};

[shader("vertex")]
VSOutput vertMain(uint vertexId : SV_VertexID)
{
    static const float2 corners[3] = {
        float2(-0.5, -0.5),
        float2(0.5, -0.5),
        float2(0.0, 0.5),
    };

    VSOutput output;
    output.position = mul(pc.model, float4(corners[vertexId], 0.0, 1.0));
    return output;
}

[shader("fragment")]
float4 fragMain(VSOutput input) : SV_Target
{
    (void)input;
    return float4(0.0, 1.0, 0.0, 1.0);
}
