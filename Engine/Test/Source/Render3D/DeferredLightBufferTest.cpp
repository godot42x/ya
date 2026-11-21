// DeferredFrameResourceSet::buildLightInstanceBuffer contract: the staging
// struct maps FIELD-BY-FIELD onto the generated GPU element (never a
// reinterpret -- the staging side carries shadow matrices the SSBO element
// does not), and only the View's shadow selection carries a far plane. Spots
// are eligible: they sample the same cube their light index owns.

#include "Render3D/Deferred/DeferredFrameResourceSet.h"
#include "Render3D/ViewRenderData.h"

#include <gtest/gtest.h>

namespace ya
{

namespace
{

ViewRenderData frameWithLights(std::initializer_list<std::pair<uint32_t, float>> kindAndFarPlane)
{
    ViewRenderData frame;
    for (const auto& [kind, farPlane] : kindAndFarPlane) {
        auto& light   = frame.lightInstances.emplace_back();
        light.kind    = kind;
        light.farPlane = farPlane;
        light.position = {1.0f, 2.0f, 3.0f};
        light.color    = {0.5f, 0.6f, 0.7f};
        light.intensity = 4.0f;
        light.spotDir  = {0.0f, 0.0f, -1.0f};
        light.innerCos = 0.9f;
        light.outerCos = 0.8f;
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

TEST(DeferredLightBufferTest, OmniInsideBudgetCarriesFarPlaneAndFields)
{
    const ViewRenderData frame = frameWithLights({{0.0f, 25.0f}});
    uint32_t slotsUsed = 99;
    const auto lights = DeferredFrameResourceSet::buildLightInstanceBuffer(
        frame, selectionOf({0}), &slotsUsed);

    ASSERT_EQ(lights.size(), 1u);
    EXPECT_EQ(lights[0].kind, 0u);
    EXPECT_FLOAT_EQ(lights[0].farPlane, 25.0f);
    EXPECT_FLOAT_EQ(lights[0].pos.x, 1.0f);
    EXPECT_FLOAT_EQ(lights[0].pos.y, 2.0f);
    EXPECT_FLOAT_EQ(lights[0].pos.z, 3.0f);
    EXPECT_FLOAT_EQ(lights[0].color.r, 0.5f);
    EXPECT_FLOAT_EQ(lights[0].intensity, 4.0f);
    EXPECT_EQ(slotsUsed, 1u);
}

TEST(DeferredLightBufferTest, OmniPastBudgetShadesUnshadowed)
{
    const ViewRenderData frame = frameWithLights({{0.0f, 25.0f}, {0.0f, 30.0f}});
    uint32_t slotsUsed = 0;
    const auto lights = DeferredFrameResourceSet::buildLightInstanceBuffer(
        frame, selectionOf({0}), &slotsUsed);

    ASSERT_EQ(lights.size(), 2u);
    EXPECT_FLOAT_EQ(lights[0].farPlane, 25.0f);
    EXPECT_FLOAT_EQ(lights[1].farPlane, 0.0f);
    EXPECT_EQ(slotsUsed, 1u);
}

TEST(DeferredLightBufferTest, ASelectedSpotCarriesItsFarPlaneAndConeFields)
{
    // A spot is a caster like any other: the selection names it, so the shadow
    // gate opens and its cone fields still reach the shader untouched.
    const ViewRenderData frame = frameWithLights({{1.0f, 40.0f}});
    uint32_t slotsUsed = 0;
    const auto lights = DeferredFrameResourceSet::buildLightInstanceBuffer(
        frame, selectionOf({0}), &slotsUsed);

    ASSERT_EQ(lights.size(), 1u);
    EXPECT_EQ(lights[0].kind, 1u);
    EXPECT_FLOAT_EQ(lights[0].farPlane, 40.0f);
    EXPECT_FLOAT_EQ(lights[0].spotDir.z, -1.0f);
    EXPECT_FLOAT_EQ(lights[0].innerCos, 0.9f);
    EXPECT_FLOAT_EQ(lights[0].outerCos, 0.8f);
    EXPECT_EQ(slotsUsed, 1u);
}

TEST(DeferredLightBufferTest, AnUnselectedSpotKeepsTheGateClosed)
{
    const ViewRenderData frame = frameWithLights({{1.0f, 40.0f}});
    uint32_t slotsUsed = 0;
    const auto lights = DeferredFrameResourceSet::buildLightInstanceBuffer(
        frame, selectionOf({}), &slotsUsed);

    ASSERT_EQ(lights.size(), 1u);
    EXPECT_FLOAT_EQ(lights[0].farPlane, 0.0f);
    EXPECT_EQ(slotsUsed, 0u);
}

TEST(DeferredLightBufferTest, ASpotSliceDoesNotNeedTheCubeGate)
{
    // Spots left the cube selection when they got slices. The cube gate
    // (farPlane) therefore stays shut, and the slice slot is the only thing
    // that tells the shader where to sample.
    ViewRenderData frame = frameWithLights({{1.0f, 40.0f}});
    frame.shadowedSpots.lightInstanceIndices[0] = 0;
    frame.shadowedSpots.count                   = 1;

    uint32_t slotsUsed = 0;
    const auto lights = DeferredFrameResourceSet::buildLightInstanceBuffer(
        frame, selectionOf({}), &slotsUsed);

    ASSERT_EQ(lights.size(), 1u);
    EXPECT_FLOAT_EQ(lights[0].farPlane, 0.0f);
    EXPECT_EQ(lights[0].spotShadowSlot, 0);
    EXPECT_EQ(slotsUsed, 0u);
}

TEST(DeferredLightBufferTest, TheSelectionDecidesWhichLightGetsTheShadowSlot)
{
    // The second light casts, the first does not: farPlane follows the
    // View's selection, not the light buffer's order.
    ViewRenderData frame = frameWithLights({{0.0f, 25.0f}, {0.0f, 30.0f}});
    frame.shadowedPointLights = selectionOf({1});
    uint32_t slotsUsed = 0;
    const auto lights = DeferredFrameResourceSet::buildLightInstanceBuffer(
        frame, frame.shadowedPointLights, &slotsUsed);

    ASSERT_EQ(lights.size(), 2u);
    EXPECT_FLOAT_EQ(lights[0].farPlane, 0.0f);
    EXPECT_FLOAT_EQ(lights[1].farPlane, 30.0f);
    EXPECT_EQ(slotsUsed, 1u);
}

TEST(DeferredLightBufferTest, GpuElementIsTheGeneratedLayout)
{
    // The upload writes these elements byte-for-byte into the storage buffer
    // the shader reads: the type must stay the generated one.
    static_assert(std::is_same_v<DeferredFrameResourceSet::LightInstanceGpu,
                                 slang_types::DeferredRender::LightPass::LightInstance>);
    static_assert(sizeof(DeferredFrameResourceSet::LightInstanceGpu) == 76);
}

} // namespace
} // namespace ya
