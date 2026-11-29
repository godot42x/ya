// The first compatible-pipeline program: a full-screen triangle with a constant colour.
//
// It carries NO uniform block, NO sampled image and NO push constant, which is what makes it the right
// first subject -- every refusal the GL bake still has (storage buffers, storage images, push constants) is
// absent here, so a failure of this program is a failure of the bake itself rather than of a capability the
// backend does not have.
//
// The triangle is generated from SV_VertexID rather than from a vertex buffer for the same reason: the
// program's only inputs are the draw's own coordinates, so the test needs no vertex data to be right.
//
// SV_VertexID is what forces the generator's SPIR-V BaseVertex rewrite (see zero_draw_parameters): Slang
// targets Vulkan, where gl_VertexIndex is the vertex id PLUS the draw's base vertex, and neither GL nor ES
// has a base-vertex draw. The engine never sets one, so the read is exactly 0.

struct VSOutput
{
    float4 position : SV_Position;
};

[shader("vertex")]
VSOutput vertMain(uint vertexId : SV_VertexID)
{
    // 0 -> (-1,-1), 1 -> (3,-1), 2 -> (-1,3): one triangle that covers the whole clip volume, so the
    // fragment stage runs over every pixel of the target and the coverage assertion is about the target
    // rather than about a small shape somewhere inside it.
    float2 uv = float2((vertexId << 1) & 2, vertexId & 2);
    VSOutput output;
    output.position = float4(uv * 2.0 - 1.0, 0.0, 1.0);
    return output;
}

[shader("fragment")]
float4 fragMain(VSOutput input) : SV_Target
{
    return float4(0.2, 0.6, 0.35, 1.0);
}
