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
};

[[vk::binding(0, 0)]] ConstantBuffer<FrameUBO, Std140DataLayout> uFrame;
[[vk::binding(0, 1)]] SamplerCube                               uSkyBox;

// A View that has no perspective divide sees one parallel direction for every pixel, so it
// has no field of view to read. Show it the 45 degree reference the editor camera is set to,
// which is what a perspective View of the same scene would see: the sky keeps its scale, and
// switching the projection does not rescale it. Deriving the reference from the View extents
// instead smears the whole panorama across the frustum (a fisheye).
static const float kOrthoReferenceTanHalfFovY = 0.41421356;  // tan(45 / 2)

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
    // A perspective matrix carries -1 in the element that makes w depend on z, an
    // orthographic one carries -n/(f-n) there, about -0.001. Which of the two symmetric
    // positions holds it depends on the matrix layout convention, so test both.
    const bool bPerspective = abs(uFrame.proj[2][3]) > 0.5 || abs(uFrame.proj[3][2]) > 0.5;

    // proj[0][0] is NDC x per view x and proj[1][1] is NDC y per view y, i.e. the
    // cotangents of the View's half angles. Their ratio is the View's aspect.
    const float2 tanHalfView = float2(1.0 / uFrame.proj[0][0], 1.0 / uFrame.proj[1][1]);
    const float  tanHalfY    = bPerspective ? tanHalfView.y : kOrthoReferenceTanHalfFovY;
    const float  tanHalfX    = bPerspective ? tanHalfView.x : tanHalfY * (tanHalfView.x / tanHalfView.y);

    const float3 viewDirection = float3(input.ndc.x * tanHalfX, input.ndc.y * tanHalfY, -1.0);
    // The frame UBO carries the view rotation with its translation dropped, so multiplying
    // the row vector by it undoes the rotation and lands the direction in world space.
    return uSkyBox.Sample(mul(viewDirection, (float3x3)uFrame.view));
}
