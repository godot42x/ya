#pragma once

#include "Render3D/Forward/ForwardFrameGraphPasses.h"
#include "Render3D/Forward/ForwardFrameResourceSet.h"
#include "Render3D/Forward/ForwardViewStage.h"
#include "Render3D/Common/IRenderPipeline.h"

#include <memory>
#include <vector>

namespace ya
{

struct ShadowStage;
class ScreenSpaceEffectRegistry;

/// Top-level Forward frame graph orchestration (FG-706).
///
/// Owns the graph build order so the pipeline no longer inlines the whole
/// viewport sequence. The pipeline stays responsible for the frame boundary
/// (resource upload), scene snapshots (direction gizmos), executor execution
/// and publishing exported outputs.
struct ForwardFrameGraphOrchestrator
{
    struct BuildDependencies
    {
        ForwardViewStage* viewStage    = nullptr;
        EntityIdPass* entityIdPass     = nullptr;
        ShadowStage*          shadowStage      = nullptr;
        PostProcessingStage*  postProcessStage = nullptr;
        /// Runs at EScreenSpacePoint::AfterLighting; null means this pipeline
        /// carries no screen-space effects.
        ScreenSpaceEffectRegistry* screenSpaceEffects = nullptr;
    };

    using BuildInputs = forward_frame_graph::BuildInputs;

    void build(const BuildDependencies& deps, const BuildInputs& inputs) const;
};

} // namespace ya
