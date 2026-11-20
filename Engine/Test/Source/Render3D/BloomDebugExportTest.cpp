#include "Render3D/Pipelines/BloomPostprocessing.h"
#include "Render3D/Common/ViewGraphName.h"

#include "Graph/RenderGraph.h"

#include <gtest/gtest.h>

namespace ya
{
namespace
{

/// The bloom chain is the one place a frame still creates textures the graph
/// owns, so an export is what decides whether they outlive it. This test holds
/// that decision down without a device: building the export list needs a graph,
/// not a renderer.
RGTextureHandle makeBloomTarget(RenderGraph& graph, const char* label)
{
    return graph.createTexture(RGTextureDesc{
        .label  = label,
        .format = BloomPostprocessing::BLOOM_FORMAT,
        .extent = Extent3D{64, 64, 1},
        .usage  = EImageUsage::ColorAttachment | EImageUsage::Sampled,
    });
}

void expectWholeChainExported(const RenderGraph& graph, uint64_t viewId, bool bExpected)
{
    EXPECT_EQ(graph.hasExportRequest(makeViewGraphName(BloomPostprocessing::kOutputExportName, viewId)), bExpected);
    EXPECT_EQ(graph.hasExportRequest(makeViewGraphName(BloomPostprocessing::kExtractExportName, viewId)), bExpected);
    EXPECT_EQ(graph.hasExportRequest(makeViewGraphName(BloomPostprocessing::kBlurPingExportName, viewId)), bExpected);
    EXPECT_EQ(graph.hasExportRequest(makeViewGraphName(BloomPostprocessing::kBlurPongExportName, viewId)), bExpected);
}

} // namespace

/// Nobody is inspecting: the four transients stay inside the frame, and the
/// graph is free to reuse their memory.
TEST(BloomDebugExportTest, NoRequestExportsNothing)
{
    RenderGraph graph;

    BloomPostprocessing::RenderDesc desc{};
    desc.viewId = 7;
    ASSERT_FALSE(desc.bExportDebugTargets);

    BloomPostprocessing::appendDebugExports(graph,
                                            desc,
                                            makeBloomTarget(graph, "Bloom.Output"),
                                            makeBloomTarget(graph, "Bloom.Extract"),
                                            makeBloomTarget(graph, "Bloom.BlurPing"),
                                            makeBloomTarget(graph, "Bloom.BlurPong"));

    expectWholeChainExported(graph, desc.viewId, false);
}

/// The inspector is open: every target the frame actually has is handed out,
/// under this View's names so two Views cannot collide.
TEST(BloomDebugExportTest, RequestExportsTheWholeChain)
{
    RenderGraph graph;

    BloomPostprocessing::RenderDesc desc{};
    desc.viewId              = 11;
    desc.bExportDebugTargets = true;

    BloomPostprocessing::appendDebugExports(graph,
                                            desc,
                                            makeBloomTarget(graph, "Bloom.Output"),
                                            makeBloomTarget(graph, "Bloom.Extract"),
                                            makeBloomTarget(graph, "Bloom.BlurPing"),
                                            makeBloomTarget(graph, "Bloom.BlurPong"));

    expectWholeChainExported(graph, desc.viewId, true);
    // ... and it exports under the View it was asked for, not under some other.
    expectWholeChainExported(graph, desc.viewId + 1, false);
}

/// Bloom off means two of the four do not exist. The request must not invent
/// names for handles the frame never made.
TEST(BloomDebugExportTest, RequestExportsOnlyTheTargetsThatExist)
{
    RenderGraph graph;

    BloomPostprocessing::RenderDesc desc{};
    desc.viewId              = 3;
    desc.bExportDebugTargets = true;

    BloomPostprocessing::appendDebugExports(graph,
                                            desc,
                                            makeBloomTarget(graph, "Bloom.Output"),
                                            RGTextureHandle{},
                                            RGTextureHandle{},
                                            RGTextureHandle{});

    EXPECT_TRUE(graph.hasExportRequest(makeViewGraphName(BloomPostprocessing::kOutputExportName, desc.viewId)));
    EXPECT_FALSE(graph.hasExportRequest(makeViewGraphName(BloomPostprocessing::kExtractExportName, desc.viewId)));
    EXPECT_FALSE(graph.hasExportRequest(makeViewGraphName(BloomPostprocessing::kBlurPingExportName, desc.viewId)));
    EXPECT_FALSE(graph.hasExportRequest(makeViewGraphName(BloomPostprocessing::kBlurPongExportName, desc.viewId)));
}

} // namespace ya
