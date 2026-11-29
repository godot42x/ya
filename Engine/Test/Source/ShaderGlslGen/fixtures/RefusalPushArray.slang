// Refusal subject: a push constant whose member is an ARRAY. Slang wraps an array
// member in a generated struct, which is why the generator's check has to look at the
// member's type rather than only at the block. A push constant is not a GL concept at
// all, so the whole block is refused by name.

struct PC
{
    float weights[4];
};

[[vk::push_constant]] ConstantBuffer<PC> pc;

[shader("fragment")]
float4 fragMain() : SV_Target
{
    return float4(pc.weights[0], 0.0, 0.0, 1.0);
}
