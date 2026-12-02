#include <gtest/gtest.h>

#include "Render3D/Services/DebugRenderSystem.h"

namespace
{

using ya::DebugNormalSettings;
using ya::DebugPrimitives;
using ya::DebugRenderSystem;

/// Every value the panel can write must come back from the next frame unchanged. The snapshot is
/// copied whole, so the failure this guards against is a second field list appearing in the copy:
/// a field added to the snapshot would then be dropped on the way through and the view option
/// would silently do nothing.
TEST(DebugPrimitivesSettings, RoundTripsEveryFieldThePanelWrites)
{
    DebugRenderSystem system;

    DebugPrimitives::SettingsSnapshot requested{};
    requested.bEnabled                      = false;
    requested.bDepthTest                    = false;
    requested.bDrawLines                    = false;
    requested.bDrawShapes                   = false;
    requested.bDrawMeshNormals              = true;
    requested.bNormalLinesStatic            = false;
    requested.bNormalLinesSkinned           = false;
    requested.bNormalLinesOnlySelected      = false;
    requested.bNormalLinesColorByNormal     = false;
    requested.normalLinesSelectedEntityCount = 2;
    requested.normalLinesSelectedEntities[0] = 11;
    requested.normalLinesSelectedEntities[1] = 22;
    requested.normalLinesMaxMeshes          = 7;
    requested.normalLinesLengthScale        = 0.25f;
    // A caller cannot supply the counters: they are outputs of the frame, not inputs.
    requested.pendingLineCount = 99;

    system.requestSettings(requested);
    system.beginFrame();

    const auto applied = system.buildSettingsSnapshot();
    EXPECT_EQ(applied.bEnabled, requested.bEnabled);
    EXPECT_EQ(applied.bDepthTest, requested.bDepthTest);
    EXPECT_EQ(applied.bDrawLines, requested.bDrawLines);
    EXPECT_EQ(applied.bDrawShapes, requested.bDrawShapes);
    EXPECT_EQ(applied.bDrawMeshNormals, requested.bDrawMeshNormals);
    EXPECT_EQ(applied.bNormalLinesStatic, requested.bNormalLinesStatic);
    EXPECT_EQ(applied.bNormalLinesSkinned, requested.bNormalLinesSkinned);
    EXPECT_EQ(applied.bNormalLinesOnlySelected, requested.bNormalLinesOnlySelected);
    EXPECT_EQ(applied.bNormalLinesColorByNormal, requested.bNormalLinesColorByNormal);
    EXPECT_EQ(applied.normalLinesSelectedEntityCount, requested.normalLinesSelectedEntityCount);
    EXPECT_EQ(applied.normalLinesSelectedEntities[0], requested.normalLinesSelectedEntities[0]);
    EXPECT_EQ(applied.normalLinesSelectedEntities[1], requested.normalLinesSelectedEntities[1]);
    EXPECT_EQ(applied.normalLinesMaxMeshes, requested.normalLinesMaxMeshes);
    EXPECT_FLOAT_EQ(applied.normalLinesLengthScale, requested.normalLinesLengthScale);
    EXPECT_EQ(applied.pendingLineCount, 0u);
}

/// The normal view reads the same snapshot, so a view option turned on in the panel has to reach
/// the pass settings without a second translation step losing it.
TEST(DebugPrimitivesSettings, NormalSettingsFollowTheSnapshot)
{
    DebugRenderSystem system;

    DebugPrimitives::SettingsSnapshot requested{};
    requested.bEnabled               = true;
    requested.bDrawMeshNormals       = true;
    requested.bNormalLinesStatic     = true;
    requested.bNormalLinesSkinned    = false;
    requested.bNormalLinesOnlySelected   = false;
    requested.bNormalLinesColorByNormal  = false;
    requested.normalLinesMaxMeshes       = 12;
    requested.normalLinesLengthScale     = 0.3f;

    system.requestSettings(requested);
    system.beginFrame();

    const DebugNormalSettings normal = system.buildNormalSettings();
    EXPECT_TRUE(normal.bEnabled);
    EXPECT_TRUE(normal.bDrawStatic);
    EXPECT_FALSE(normal.bDrawSkinned);
    EXPECT_FALSE(normal.bOnlySelected);
    EXPECT_FALSE(normal.bColorByNormal);
    EXPECT_EQ(normal.maxMeshes, 12u);
    EXPECT_FLOAT_EQ(normal.lineLengthScale, 0.3f);
}

/// Off is off: a frame with the view option disabled reports it, so the render graph can leave the
/// pass out instead of recording one that draws nothing.
TEST(DebugPrimitivesSettings, NormalSettingsReportTheViewOptionAsItIs)
{
    DebugRenderSystem system;

    DebugPrimitives::SettingsSnapshot requested{};
    requested.bDrawMeshNormals = false;
    system.requestSettings(requested);
    system.beginFrame();

    EXPECT_FALSE(system.buildNormalSettings().bEnabled);
}

/// The line is scaled by the distance to it, so it holds its size on screen. Scaled by the mesh's
/// own radius instead, a terrain's normals become lines across the viewport while a pebble's are
/// invisible -- which is exactly what the view looked like before this.
TEST(DebugPrimitivesSettings, NormalLineLengthIsAFractionOfTheViewportHeight)
{
    // projection[1][1] = 2 for a 90-degree vertical fov: NDC y = viewY / depth, so
    // at depth 10 the visible half-height is 10 world units and 5% is 0.5.
    constexpr float kProjY = 2.0f;
    EXPECT_FLOAT_EQ(ya::normalLineLength(10.0f, kProjY, 0.05f), 0.5f);
    EXPECT_FLOAT_EQ(ya::normalLineLength(20.0f, kProjY, 0.05f), 1.0f);

    // Linear in the scale, so the panel's drag is a straight zoom.
    EXPECT_FLOAT_EQ(ya::normalLineLength(10.0f, kProjY, 0.1f), 1.0f);

    // A wider projection term means fewer world units per NDC unit: the same
    // fraction of the screen is less world.
    EXPECT_FLOAT_EQ(ya::normalLineLength(10.0f, 4.0f, 0.05f), 0.25f);

    // An orthographic view has w == 1 and its height in the projection; the same
    // formula still yields the same fraction of the viewport.
    EXPECT_FLOAT_EQ(ya::normalLineLength(1.0f, 0.1f, 0.05f), 1.0f);

    // A line on the near plane still has a drawable length.
    EXPECT_GT(ya::normalLineLength(0.0f, kProjY, 0.05f), 0.0f);
}

} // namespace
