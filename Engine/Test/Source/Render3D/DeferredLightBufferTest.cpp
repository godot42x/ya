// DeferredFrameResourceSet::buildLightInstanceBuffer contract: the View's
// selections write each light's shadow record once (slice + view-projection),
// and this fill only adds the map's own texel size and depth slack. The
// staging struct maps field-by-field onto the generated GPU element.

#include "Render3D/Deferred/DeferredFrameResourceSet.h"
#include "Render3D/ViewRenderData.h"
#include "Render3D/Shadow/Common/ShadowRuntimeState.h"

#include <gtest/gtest.h>

namespace ya
{

namespace
{

ShadowRuntimeState shadowStateWith(float spotTexelSize, float bias)
{
    ShadowRuntimeState state{};
    state.spotShadowTexelSize = spotTexelSize;
    state.bias                = bias;
    return state;
}

ViewRenderData frameWithLights(std::initializer_list<std::pair<uint32_t, float>> kindAndRange)
{
    ViewRenderData frame;
    for (const auto& [kind, range] : kindAndRange) {
        auto& light     = frame.lightInstances.emplace_back();
        light.kind      = kind;
        light.range     = range;
        light.position  = {1.0f, 2.0f, 3.0f};
        light.color     = {0.5f, 0.6f, 0.7f};
        light.intensity = 4.0f;
        light.spotDir   = {0.0f, 0.0f, -1.0f};
        light.innerCos  = 0.9f;
        light.outerCos  = 0.8f;
    }
    frame.numLightInstances = static_cast<uint32_t>(frame.lightInstances.size());
    return frame;
}

PointShadowSelection selectionOf(std::initializer_list<uint32_t> indices)
{
    PointShadowSelection selection{};
    for (const uint32_t index : indices) {
        selection.lightInstanceIndices[selection.count++] = index;
    }
    return selection;
}

TEST(DeferredLightBufferTest, FieldsAndShadowRecordReachTheGpuElement)
{
    ViewRenderData frame = frameWithLights({{0.0f, 25.0f}});
    frame.lightInstances[0].shadow.mapIndex = 2;

    uint32_t slotsUsed = 99;
    const auto lights = DeferredFrameResourceSet::buildLightInstanceBuffer(
        frame, selectionOf({0}), shadowStateWith(1.0f / 1024.0f, 0.0005f), &slotsUsed);

    ASSERT_EQ(lights.size(), 1u);
    EXPECT_EQ(lights[0].kind, 0u);
    EXPECT_FLOAT_EQ(lights[0].range, 25.0f);
    EXPECT_FLOAT_EQ(lights[0].position.x, 1.0f);
    EXPECT_FLOAT_EQ(lights[0].position.y, 2.0f);
    EXPECT_FLOAT_EQ(lights[0].position.z, 3.0f);
    EXPECT_FLOAT_EQ(lights[0].color.r, 0.5f);
    EXPECT_FLOAT_EQ(lights[0].intensity, 4.0f);
    EXPECT_EQ(lights[0].shadow.mapIndex, 2);
    // A cube map's texel size is its own resolution; its compare uses world
    // distance, so no depth bias rides along.
    EXPECT_FLOAT_EQ(lights[0].shadow.texelSize, 1.0f / 512.0f);
    EXPECT_FLOAT_EQ(lights[0].shadow.bias, 0.0f);
    EXPECT_EQ(slotsUsed, 1u);
}

TEST(DeferredLightBufferTest, ALightTheViewDidNotSelectStaysClosed)
{
    const ViewRenderData frame = frameWithLights({{0.0f, 25.0f}, {0.0f, 30.0f}});
    uint32_t              slotsUsed = 0;
    const auto            lights    = DeferredFrameResourceSet::buildLightInstanceBuffer(
        frame, selectionOf({0}), shadowStateWith(1.0f / 1024.0f, 0.0005f), &slotsUsed);

    ASSERT_EQ(lights.size(), 2u);
    EXPECT_EQ(lights[0].shadow.mapIndex, -1);
    EXPECT_EQ(lights[1].shadow.mapIndex, -1);
    EXPECT_EQ(slotsUsed, 1u);
}

TEST(DeferredLightBufferTest, EachLightKeepsItsOwnRecord)
{
    // No back-mapping: the record already says which map the light reads, so
    // the second light's slice never lands on the first.
    ViewRenderData frame = frameWithLights({{1.0f, 40.0f}, {1.0f, 50.0f}});
    frame.lightInstances[0].shadow.mapIndex = -1;
    frame.lightInstances[1].shadow.mapIndex = 1;
    frame.lightInstances[1].shadow.viewProjection[0][0] = 2.0f;

    uint32_t   slotsUsed = 0;
    const auto lights    = DeferredFrameResourceSet::buildLightInstanceBuffer(
        frame, selectionOf({}), shadowStateWith(1.0f / 1024.0f, 0.0005f), &slotsUsed);

    ASSERT_EQ(lights.size(), 2u);
    EXPECT_EQ(lights[0].shadow.mapIndex, -1);
    EXPECT_EQ(lights[1].shadow.mapIndex, 1);
    EXPECT_FLOAT_EQ(lights[1].shadow.viewProjection[0][0], 2.0f);
}

TEST(DeferredLightBufferTest, ASpotCarriesConeFieldsAndItsSlice)
{
    ViewRenderData frame = frameWithLights({{1.0f, 40.0f}});
    frame.lightInstances[0].shadow.mapIndex = 0;

    uint32_t   slotsUsed = 0;
    const auto lights    = DeferredFrameResourceSet::buildLightInstanceBuffer(
        frame, selectionOf({}), shadowStateWith(1.0f / 1024.0f, 0.0005f), &slotsUsed);

    ASSERT_EQ(lights.size(), 1u);
    EXPECT_EQ(lights[0].kind, 1u);
    EXPECT_FLOAT_EQ(lights[0].spotDir.z, -1.0f);
    EXPECT_FLOAT_EQ(lights[0].innerCos, 0.9f);
    EXPECT_FLOAT_EQ(lights[0].outerCos, 0.8f);
    EXPECT_EQ(lights[0].shadow.mapIndex, 0);
    // A spot slice is a depth map: its own extent and the View's depth slack.
    EXPECT_FLOAT_EQ(lights[0].shadow.texelSize, 1.0f / 1024.0f);
    EXPECT_FLOAT_EQ(lights[0].shadow.bias, 0.0005f);
    EXPECT_EQ(slotsUsed, 0u);
}

TEST(DeferredLightBufferTest, GpuElementIsTheGeneratedLayout)
{
    // The upload writes these elements byte-for-byte into the storage buffer
    // the shader reads: the type must stay the generated one.
    static_assert(std::is_same_v<DeferredFrameResourceSet::LightInstanceGpu,
                                 slang_types::DeferredRender::LightPass::LightInstance>);
    static_assert(sizeof(DeferredFrameResourceSet::LightInstanceGpu) == 160);
}

} // namespace
} // namespace ya
