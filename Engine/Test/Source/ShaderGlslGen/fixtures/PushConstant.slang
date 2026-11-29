// Positive subject for the one push-constant shape the compatible pipeline CAN carry:
// scalar and vector members only. Slang/Vulkan keeps them in a push-constant block, which
// GL has no concept of, so the generator emits them as an ordinary uniform block and
// reports their offsets through reflection; an array or struct member is refused by name
// instead (see RefusalPushArray.slang).

struct PC
{
    float4 tint;
    float scale;
};

[[vk::push_constant]] ConstantBuffer<PC> pc;

[shader("fragment")]
float4 fragMain() : SV_Target
{
    return float4(pc.tint.rgb * pc.scale, 1.0);
}
