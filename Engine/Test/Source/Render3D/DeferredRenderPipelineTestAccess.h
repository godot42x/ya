#pragma once

#include "Render3D/Deferred/DeferredRenderPipeline.h"

namespace ya
{

/// Reaches the deferred pipeline's private settings and registries.
///
/// One definition, because two test files once carried a class of this name with different
/// members: a method added on one side was invisible on the other, and nothing pointed that out.
class DeferredRenderPipelineTestAccess
{
  public:
    static void applyPendingSettings(DeferredRenderPipeline& pipeline)
    {
        pipeline.applyPendingSettings();
    }

    static void loadPersistentSettings(DeferredRenderPipeline& pipeline)
    {
        pipeline.loadPersistentSettings();
    }

    /// Attach a bare stage so a test can watch a settings round-trip land on it
    /// without a render backend behind the pipeline.
    static void attachSSAOStage(DeferredRenderPipeline& pipeline, stdptr<SSAOStage> stage)
    {
        pipeline._ssaoStage = std::move(stage);
    }

    /// The pipeline's own registry -- the same list the view build walks, so the test registers
    /// where the pipeline would and does not build a second one that nothing reads.
    static ScreenSpaceEffectRegistry& screenSpaceEffects(DeferredRenderPipeline& pipeline)
    {
        return pipeline._screenSpaceEffects;
    }

    static RGTextureHandle applyAfterLightingScreenSpaceEffects(DeferredRenderPipeline& pipeline,
                                                               RenderGraph& graph,
                                                               const RenderStageContext& stageCtx,
                                                               FrameRecording* submission,
                                                               const DeferredFrameGraphResources& graphResources,
                                                               uint64_t viewId,
                                                               Extent2D viewExtent,
                                                               bool bExportDebugTargets = false)
    {
        return pipeline.applyAfterLightingScreenSpaceEffects(graph, stageCtx, submission, graphResources, viewId, viewExtent,
                                                              bExportDebugTargets);
    }
};

} // namespace ya
