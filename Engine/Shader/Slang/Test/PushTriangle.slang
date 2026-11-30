// Positive subject for the GL push-constant emulation: the same triangle, whose color and whose
// placement come from a push-constant block. GL has no push-constant stage, so the generator emits
// the block as one plain uniform struct (pc.<member>) and the backend writes each member with the
// setter its type asks for. Two draws with two blocks therefore have to produce two frames.
//
// The member offsets are the test's too: its assertions read them out of the translator's
// reflection instead of restating them.
struct PushValues
{
    float4 tint;
    float2 shift;
    float  scale;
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
    output.position = float4(corners[vertexId] * pc.scale + pc.shift, 0.0, 1.0);
    return output;
}

[shader("fragment")]
float4 fragMain(VSOutput input) : SV_Target
{
    (void)input;
    return pc.tint;
}
