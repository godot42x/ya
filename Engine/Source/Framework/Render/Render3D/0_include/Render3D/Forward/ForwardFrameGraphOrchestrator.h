#pragma once

#include "Render3D/Forward/ForwardFrameGraphPasses.h"
#include "Render3D/Common/DebugNormalSettings.h"
#include "Render3D/Forward/ForwardFrameResourceSet.h"
#include "Render3D/Forward/ForwardViewStage.h"
#include "Render3D/Common/IRenderPipeline.h"

#include <memory>
#include <vector>

namespace ya
{

struct ShadowStage;
struct TaaStage;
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
        Sprite2DStage*    spriteStage  = nullptr;
        EntityIdPass* entityIdPass     = nullptr;
        /// The normal-line pass and the settings it draws with; off means the pass is not appended.
        DebugNormalPass*    debugNormalPass    = nullptr;
        DebugNormalSettings debugNormalSettings{};
        ShadowStage*          shadowStage      = nullptr;
        PostProcessingStage*  postProcessStage = nullptr;
        /// Runs at EScreenSpacePoint::AfterLighting; null means this pipeline
        /// carries no screen-space effects.
        ScreenSpaceEffectRegistry* screenSpaceEffects = nullptr;
        /// The temporal resolve, appended once per View after the 3D colour is
        /// final and before postprocess. Null or disabled passes the stream through.
        TaaStage*                  taaStage = nullptr;
    };

    using BuildInputs = forward_frame_graph::BuildInputs;

    void build(const BuildDependencies& deps, const BuildInputs& inputs) const;
};

} // namespace ya
