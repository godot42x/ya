// Positive subject for the member types the GL sink has to tell apart: a float vector, an int
// vector, a float vector with a different width and a matrix. GL has no push constants, so the
// generator emits them as one plain uniform struct; what the sink needs is each member's kind,
// component count and place in the push-constant layout (never the GLSL struct's own layout).
//
// A 64-bit or floating-point-64 member is refused by name instead: GL has no uniform setter that
// could carry it, and narrowing it would be a silent value change.
struct Mixed
{
    float4  tint;
    int2    mode;
    float3  scale;
    float3x3 basis;
};

[[vk::push_constant]] ConstantBuffer<Mixed> pc;

[shader("fragment")]
float4 fragMain() : SV_Target
{
    const float3 basisRow = pc.basis[0];
    return float4(pc.tint.rgb * pc.scale * basisRow.x + float3(pc.mode.x, pc.mode.y, 0.0), 1.0);
}
