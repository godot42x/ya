#include "Render3D/Deferred/DeferredFrameGraphPasses.h"
#include "Render3D/Deferred/DeferredFrameGraphResources.h"
#include "Render3D/Common/ViewGraphName.h"

#include "Graph/RenderGraph.h"

#include <gtest/gtest.h>

namespace ya
{
namespace
{

RGTextureHandle makeTarget(RenderGraph& graph, const char* label)
{
    return graph.createTexture(RGTextureDesc{
        .label  = label,
        .format = EFormat::R16G16B16A16_SFLOAT,
        .extent = Extent3D{64, 64, 1},
        .usage  = EImageUsage::ColorAttachment | EImageUsage::Sampled,
    });
}

DeferredFrameGraphResources makeDeferredOutputs(RenderGraph& graph)
{
    DeferredFrameGraphResources resources{};
    resources.textures.viewColor   = makeTarget(graph, "Deferred.View.Color");
    resources.textures.gBufferDepth = makeTarget(graph, "Deferred.GBuffer.Depth");
    resources.textures.entityId    = makeTarget(graph, "Deferred.View.EntityId");
    for (auto& color : resources.textures.gBufferColors) {
        color = makeTarget(graph, "Deferred.GBuffer.Color");
    }
    resources.textures.ssao = makeTarget(graph, "Deferred.SSAO.Output");
    return resources;
}

} // namespace

/// The View's own outputs have readers outside the graph -- the compositor, the
/// overlays, picking -- so they are published every frame. The GBuffer colours
/// and SSAO have no other reader and belong to the inspector.
TEST(TransientDebugExportTest, DeferredPublishesOnlyTheViewOutputsByDefault)
{
    RenderGraph graph;
    const auto  resources = makeDeferredOutputs(graph);
    constexpr uint64_t viewId = 9;

    deferred_frame_graph_passes::exportGraphOutputs(graph, resources, viewId);

    EXPECT_TRUE(graph.hasExportRequest(makeViewGraphName(deferred_graph_exports::viewColor, viewId)));
    EXPECT_TRUE(graph.hasExportRequest(makeViewGraphName(deferred_graph_exports::gBufferDepth, viewId)));
    EXPECT_TRUE(graph.hasExportRequest(makeViewGraphName(deferred_graph_exports::entityId, viewId)));

    EXPECT_FALSE(graph.hasExportRequest(makeViewGraphName(deferred_graph_exports::ssao, viewId)));
    for (const auto& color : deferred_graph_exports::gBufferColor) {
        EXPECT_FALSE(graph.hasExportRequest(makeViewGraphName(color, viewId)));
    }
}

TEST(TransientDebugExportTest, DeferredPublishesTheInspectorTargetsWhenAsked)
{
    RenderGraph graph;
    const auto  resources = makeDeferredOutputs(graph);
    constexpr uint64_t viewId = 4;

    deferred_frame_graph_passes::exportGraphOutputs(graph, resources, viewId, /*bExportDebugTargets=*/true);

    EXPECT_TRUE(graph.hasExportRequest(makeViewGraphName(deferred_graph_exports::ssao, viewId)));
    for (const auto& color : deferred_graph_exports::gBufferColor) {
        EXPECT_TRUE(graph.hasExportRequest(makeViewGraphName(color, viewId)));
    }
}

} // namespace ya
