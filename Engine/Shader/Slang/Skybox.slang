// Skybox background cube.
//
// The cube is a direction carrier, not geometry: its transformed position is written
// straight into clip space so the sky covers the whole View whatever the projection is.
// Projecting it through the camera instead makes the sky exactly as large as the
// projection says, which under an orthographic View is one world unit in the middle of
// the screen and nothing anywhere else.
//
// The direction is reconstructed per pixel rather than interpolated from the cube's
// vertices: the screen-to-direction mapping is not linear, and a linear one stretches
// the sky at the edges of the View.
//
// Bindings are unchanged: set 0 binding 0 carries the frame matrices, set 1 binding 0
// the cube map.

struct FrameUBO
{
    float4x4 proj;
    float4x4 view;
    // Orthographic projections do not encode a field of view. The camera that
    // owns this View still has one, so it is written here instead of being
    // inferred from the matrix.
    float tanHalfFovY;
    // Which projection the matrices above are. The camera declares it; this
    // shader does not try to recover it from matrix elements, because an
    // orthographic volume with zFar under 3 * zNear puts a value in the same
    // slot a perspective matrix uses for -1.
    bool bOrthographic;
};

[[vk::binding(0, 0)]] ConstantBuffer<FrameUBO, Std140DataLayout> uFrame;
[[vk::binding(0, 1)]] SamplerCube                               uSkyBox;

struct VertexInput
{
    [[vk::location(0)]] float3 pos : POSITION;
};

struct VertexOutput
{
    float4 sv_position : SV_Position;
    [[vk::location(0)]] float2 ndc : NDC;
};

[shader("vertex")]
VertexOutput vertMain(VertexInput input)
{
    VertexOutput output;
    // The unit cube's side faces span +-0.5, so twice that is the whole clip square. The
    // front and back faces land on top of each other; the cube is drawn without depth
    // writes, so the duplicate costs a triangle and not a pixel.
    output.ndc         = input.pos.xy * 2.0;
    output.sv_position = float4(output.ndc, 1.0, 1.0);
    return output;
}

[shader("fragment")]
float4 fragMain(VertexOutput input) : SV_Target
{
    // proj[0][0] is NDC x per view x and proj[1][1] is NDC y per view y, i.e. the
    // cotangents of the View's half angles. Their ratio is the View's aspect.
    const float2 tanHalfView = float2(1.0 / uFrame.proj[0][0], 1.0 / uFrame.proj[1][1]);
    const float  tanHalfY    = uFrame.bOrthographic ? uFrame.tanHalfFovY : tanHalfView.y;
    const float  tanHalfX    = uFrame.bOrthographic ? tanHalfY * (tanHalfView.x / tanHalfView.y)
                                                    : tanHalfView.x;

    const float3 viewDirection = float3(input.ndc.x * tanHalfX, input.ndc.y * tanHalfY, -1.0);
    // The frame UBO carries the view rotation with its translation dropped, so multiplying
    // the row vector by it undoes the rotation and lands the direction in world space.
    return uSkyBox.Sample(mul(viewDirection, (float3x3)uFrame.view));
}
