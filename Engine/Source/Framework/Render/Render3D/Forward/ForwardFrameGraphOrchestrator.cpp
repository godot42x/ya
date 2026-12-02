#include "Render3D/Forward/ForwardFrameGraphOrchestrator.h"

#include "Graph/RenderGraphImportUtils.h"
#include "Render3D/Shadow/ShadowStage.h"
#include "Render3D/Forward/ForwardFrameGraphPasses.h"
#include "Render3D/Common/TaaStage.h"
#include "Render3D/Common/ViewTargetStore.h"

namespace ya
{

void ForwardFrameGraphOrchestrator::build(const BuildDependencies& deps, const BuildInputs& inputs) const
{
    YA_CORE_ASSERT(inputs.graph != nullptr, "ForwardFrameGraphOrchestrator requires a render graph");
    YA_CORE_ASSERT(inputs.stageCtx != nullptr, "ForwardFrameGraphOrchestrator requires a stage context");
    YA_CORE_ASSERT(inputs.viewRTSpec != nullptr, "ForwardFrameGraphOrchestrator requires a view render target spec");
    YA_CORE_ASSERT(inputs.postContext != nullptr, "ForwardFrameGraphOrchestrator requires a postprocess context");
    YA_CORE_ASSERT(deps.viewStage != nullptr, "ForwardFrameGraphOrchestrator requires a viewport stage");
    YA_CORE_ASSERT(deps.entityIdPass != nullptr, "ForwardFrameGraphOrchestrator requires an entity-id pass");
    YA_CORE_ASSERT(deps.postProcessStage != nullptr, "ForwardFrameGraphOrchestrator requires a postprocess stage");

    auto& graph = *inputs.graph;
    const RGImportScope importScope(graph, inputs.viewId);

    ShadowGraphOutputs shadowOutputs;
    if (deps.shadowStage && inputs.bEnableShadow) {
        shadowOutputs = deps.shadowStage->appendGraphPasses(
            graph, *inputs.stageCtx, inputs.shadowPrepared, inputs.familyPredecessor);
    }

    const auto graphResources = forward_frame_graph::createViewResources(
        graph,
        *inputs.viewRTSpec,
        shadowOutputs.shadowDepth,
        shadowOutputs.pointShadow,
        shadowOutputs.spotShadow,
        inputs.viewId,
        *inputs.targets);
    const forward_frame_graph::Dependencies passDeps{
        .viewStage         = deps.viewStage,
        .spriteStage       = deps.spriteStage,
        .entityIdPass      = deps.entityIdPass,        .debugNormalPass   = deps.debugNormalPass,
        .debugNormalSettings = deps.debugNormalSettings,
        .postProcessStage  = deps.postProcessStage,
        .screenSpaceEffects = deps.screenSpaceEffects,
    };

    // The colour stream leaves the opaque pass through the AfterLighting seam and
    // may come back as an effect's own image; everything after it -- skybox,
    // transparent, postprocess, the exported View colour -- has to use that one.
    RGTextureHandle colorStream = graphResources.color;
    forward_frame_graph::appendViewPasses(graph, passDeps, inputs, graphResources, colorStream);

    // The 3D colour is final here -- opaque, the AfterLighting seam and skybox
    // have all written it -- so this is where the temporal resolve belongs:
    // before bloom (so it resolves the renderer's image, not a graded one) and
    // before finalize. Same stage the deferred strategy hands its stream to;
    // only the producer differs.
    if (deps.taaStage != nullptr && deps.taaStage->isEnabled()) {
        TaaPassContext taaCtx{
            .graph       = graph,
            .stageCtx    = *inputs.stageCtx,
            .submission  = inputs.submission,
            .viewId      = inputs.viewId,
            // A resize, a format change or a pipeline switch replaces the
            // allocation, and the history must not survive it.
            .targetGeneration = inputs.targets && inputs.targets->allocation
                                    ? inputs.targets->allocation->generation
                                    : 0,
            .scene       = inputs.stageCtx->derivedScene,
            .viewExtent  = graphResources.viewExtent,
            .color       = colorStream,
            .depth       = graphResources.depth,
            // Every forward pass rasterizes through the engine's flipped viewport,
            // so the colour stream is "y up".
        };

        RGTextureHandle resolved = colorStream;
        if (deps.taaStage->appendGraphPass(taaCtx, resolved)) {
            colorStream = resolved;
        }
        else {
            static bool bReportedMissingResolve = false;
            if (!bReportedMissingResolve) {
                bReportedMissingResolve = true;
                YA_CORE_ERROR("[TAA] resolve pass could not be appended for forward view {}; the view "
                              "is jittered without a resolve",
                              inputs.viewId);
            }
        }
    }
    forward_frame_graph::appendPostprocessPasses(graph, passDeps, inputs, graphResources, colorStream);
    forward_frame_graph::exportGraphOutputs(graph,
                                            graphResources,
                                            colorStream,
                                            inputs.viewId,
                                            inputs.bExportDebugTargets);
}

} // namespace ya
