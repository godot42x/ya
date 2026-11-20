#include "Graph/RenderGraph.h"
#include "Render3D/Common/SceneRenderScheduler.h"
#include "Render3D/Common/TaaStage.h"
#include "Render3D/Common/ViewGraphName.h"
#include "Render3D/Deferred/DeferredFrameGraphPasses.h"
#include "Render3D/Deferred/DeferredFrameGraphResources.h"
#include "Render3D/RenderRuntime.h"
#include "Render3D/ScreenSpace/SSRStage.h"

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace ya
{
namespace
{

constexpr uint64_t kRequestedView = 7;
constexpr uint64_t kOtherView     = 8;

RGTextureHandle makeTarget(RenderGraph& graph, const char* label)
{
    return graph.createTexture(RGTextureDesc{
        .label  = label,
        .format = EFormat::R16G16B16A16_SFLOAT,
        .extent = Extent3D{64, 64, 1},
        .usage  = EImageUsage::ColorAttachment | EImageUsage::Sampled,
    });
}

/// The inspector-only names the Deferred View graph publishes itself: the G-buffer
/// colours and the SSAO term. Every one of them is an export a *closed panel* must
/// not make, so the list is the assertion -- a new debug target that forgets to
/// gate itself fails here by name.
///
/// The effect-owned transients (SSR's reflection, TAA's two views, the bloom
/// chain) are published by their own stages from the same per-View field on
/// their pass context; `TransientDebugExportTest` covers that decision shape.
[[nodiscard]] std::vector<std::string> deferredInspectorExportNames(uint64_t viewId)
{
    std::vector<std::string> names;
    for (const std::string_view name : deferred_graph_exports::gBufferColor) {
        names.push_back(makeViewGraphName(name, viewId));
    }
    names.push_back(makeViewGraphName(deferred_graph_exports::ssao, viewId));
    return names;
}

/// A graph holding this View's attachments plus the two transients that only
/// the inspector ever sees. Enough for exportGraphOutputs to have something to
/// name, and no device anywhere.
[[nodiscard]] DeferredFrameGraphResources makeViewResources(RenderGraph& graph)
{
    DeferredFrameGraphResources resources{};
    for (uint32_t index = 0; index < resources.textures.gBufferColors.size(); ++index) {
        resources.textures.gBufferColors[index] =
            makeTarget(graph, ("GBuffer" + std::to_string(index)).c_str());
    }
    resources.textures.gBufferDepth = makeTarget(graph, "Depth");
    resources.textures.viewColor    = makeTarget(graph, "ViewColor");
    resources.textures.entityId     = makeTarget(graph, "EntityId");
    resources.textures.ssao         = makeTarget(graph, "SSAO");
    return resources;
}

SceneViewTask makeTask(uint64_t viewId)
{
    SceneViewTask task{};
    task.desc.viewId = static_cast<SceneViewId>(viewId);
    return task;
}

} // namespace

/// The graph a frame with nobody looking builds: the View's own outputs (the
/// compositor and picking read those) and none of the inspector-only targets.
TEST(PerViewDebugExportTest, AFrameNobodyInspectsExportsNoDebugTarget)
{
    RenderGraph                 graph;
    DeferredFrameGraphResources resources = makeViewResources(graph);

    deferred_frame_graph_passes::exportGraphOutputs(graph, resources, kRequestedView, /*bExportDebugTargets=*/false);

    // The View's outputs are the frame's answer, so they are always published.
    EXPECT_TRUE(graph.hasExportRequest(makeViewGraphName(deferred_graph_exports::viewColor, kRequestedView)));
    EXPECT_TRUE(graph.hasExportRequest(makeViewGraphName(deferred_graph_exports::gBufferDepth, kRequestedView)));
    EXPECT_TRUE(graph.hasExportRequest(makeViewGraphName(deferred_graph_exports::entityId, kRequestedView)));

    // ...and not one inspector-only name is in the graph.
    for (const std::string& name : deferredInspectorExportNames(kRequestedView)) {
        EXPECT_FALSE(graph.hasExportRequest(name)) << name;
    }
}

/// The inspector asked for this View: exactly its names appear, under its own
/// View id. Another View recording in the same frame publishes nothing.
TEST(PerViewDebugExportTest, TheRequestedViewExportsItsDebugTargetsAndOnlyItsOwn)
{
    RenderGraph                 graph;
    DeferredFrameGraphResources resources = makeViewResources(graph);

    deferred_frame_graph_passes::exportGraphOutputs(graph, resources, kRequestedView, /*bExportDebugTargets=*/true);

    for (const std::string& name : deferredInspectorExportNames(kRequestedView)) {
        EXPECT_TRUE(graph.hasExportRequest(name)) << name;
    }
    for (const std::string& name : deferredInspectorExportNames(kOtherView)) {
        EXPECT_FALSE(graph.hasExportRequest(name)) << name;
    }
    // The effect-owned transients are not this function's exports, requested or
    // not: their stages publish them from their own pass context.
    EXPECT_FALSE(graph.hasExportRequest(makeViewGraphName(TaaStage::kHistoryWeightExportName, kRequestedView)));
    EXPECT_FALSE(graph.hasExportRequest(makeViewGraphName(SSRStage::kReflectionExportName, kRequestedView)));
}

/// The routing rule the runtime applies before any graph exists: the request
/// names one View, and it marks exactly that View's recording input.
TEST(PerViewDebugExportTest, TheRequestMarksExactlyTheViewItNames)
{
    SceneViewTask             requestedTask = makeTask(kRequestedView);
    SceneViewTask             otherTask     = makeTask(kOtherView);
    std::vector<PreparedView> views{
        PreparedView{.task = &requestedTask},
        PreparedView{.task = &otherTask},
    };

    EXPECT_TRUE(applyDebugExportRequest(static_cast<SceneViewId>(kRequestedView), views));
    EXPECT_TRUE(views[0].bDebugExportsRequested);
    EXPECT_FALSE(views[1].bDebugExportsRequested);

    // Asking again for the other View moves the request; it does not accumulate.
    EXPECT_TRUE(applyDebugExportRequest(static_cast<SceneViewId>(kOtherView), views));
    EXPECT_FALSE(views[0].bDebugExportsRequested);
    EXPECT_TRUE(views[1].bDebugExportsRequested);

    // Nobody asking clears every View.
    EXPECT_FALSE(applyDebugExportRequest(0, views));
    EXPECT_FALSE(views[0].bDebugExportsRequested);
    EXPECT_FALSE(views[1].bDebugExportsRequested);
}

/// A request that names a View this frame does not record resolves to "nobody
/// exports" and reports itself (the runtime turns the false into one ERROR). The
/// alternative -- falling back to exporting every View -- is the silent version
/// of the same bug.
TEST(PerViewDebugExportTest, AnUnknownViewExportsNothingAndReportsIt)
{
    SceneViewTask             otherTask = makeTask(kOtherView);
    std::vector<PreparedView> views{PreparedView{.task = &otherTask}};

    EXPECT_FALSE(applyDebugExportRequest(static_cast<SceneViewId>(kRequestedView), views));
    EXPECT_FALSE(views[0].bDebugExportsRequested);
}

/// The public seam the editor uses: the request carries the View the inspector
/// is looking at, and asking about another View answers false -- there is no
/// frame-wide flag left to leak.
TEST(PerViewDebugExportTest, TheRuntimeRequestNamesItsView)
{
    RenderRuntime device;

    device.requestDebugExports(static_cast<SceneViewId>(kRequestedView), true);
    EXPECT_TRUE(device.isDebugExportRequestedFor(static_cast<SceneViewId>(kRequestedView)));
    EXPECT_FALSE(device.isDebugExportRequestedFor(static_cast<SceneViewId>(kOtherView)));

    // Clearing (the panel stopped drawing) answers false for every View, which is
    // what "the debug path is not walked" hangs on.
    device.requestDebugExports(static_cast<SceneViewId>(kRequestedView), false);
    EXPECT_FALSE(device.isDebugExportRequestedFor(static_cast<SceneViewId>(kRequestedView)));
    EXPECT_FALSE(device.isDebugExportRequestedFor(static_cast<SceneViewId>(kOtherView)));
}

} // namespace ya
