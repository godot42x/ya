// The first compatible-pipeline program: one triangle with a constant colour.
//
// It carries NO uniform block, NO sampled image and NO push constant, which is what makes it the right
// first subject -- every refusal the GL producer still has (storage buffers, storage images, push
// constants) is absent here, so a failure of this program is a failure of the producer itself rather
// than of a capability the backend does not have.
//
// The triangle comes from SV_VertexID rather than from a vertex buffer: the program's only inputs are
// the draw's own coordinates, so the test needs no vertex data to be right. That read is also what
// forces the generator's SPIR-V BaseVertex rewrite -- Slang targets Vulkan, where gl_VertexIndex is
// the vertex id PLUS the draw's base vertex, and neither GL nor ES has a base-vertex draw. The engine
// never sets one, so the read is exactly 0.
//
// The vertices are the triangle the windowed frame tests already assert on (+-0.8, apex at 0.8): the
// first slice's pixel expectations are that known-good frame's, so this program is what has to
// reproduce it, not the other way round.

struct VSOutput
{
    float4 position : SV_Position;
};

[shader("vertex")]
VSOutput vertMain(uint vertexId : SV_VertexID)
{
    float2 corner;
    if (vertexId == 0)
    {
        corner = float2(-0.8, -0.8);
    }
    else if (vertexId == 1)
    {
        corner = float2(0.8, -0.8);
    }
    else
    {
        corner = float2(0.0, 0.8);
    }

    VSOutput output;
    output.position = float4(corner, 0.0, 1.0);
    return output;
}

[shader("fragment")]
float4 fragMain(VSOutput input) : SV_Target
{
    return float4(1.0, 0.25, 0.0, 1.0);
}
