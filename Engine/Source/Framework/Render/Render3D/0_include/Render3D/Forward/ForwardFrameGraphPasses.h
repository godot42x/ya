#pragma once

#include "Render3D/Forward/ForwardFrameGraphResources.h"
#include "Render3D/Common/DebugNormalSettings.h"
#include "Render3D/Forward/ForwardFrameResourceSet.h"
#include "Render3D/Forward/ForwardViewStage.h"
#include "Render3D/Shadow/IShadowTechnique.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

namespace ya
{

struct EntityIdPass;
struct DebugNormalPass;
struct Sprite2DStage;
struct FrameContext;
class FrameRecording;
struct PostProcessingStage;
struct RenderTargetSpec;
struct ViewTargetLease;
class ScreenSpaceEffectRegistry;

namespace forward_frame_graph
{

struct ViewGraphResources
{
    RGTextureHandle       color{};
    /// World normal written by the opaque pass as its second color target. This
    /// is what lets a screen-space effect use a real normal on the forward path.
    RGTextureHandle       normals{};
    RGTextureHandle       resolve{};
    RGTextureHandle       depth{};
    RGTextureHandle       entityId{};
    RGTextureHandle       display{};
    RGTextureHandle       bloomExtract{};
    RGTextureHandle       bloomBlur{};
    RGTextureHandle       bloomComposite{};
    std::optional<RGTextureHandle> shadowDepth{};
    std::optional<RGTextureHandle> pointShadow{};
    std::optional<RGTextureHandle> spotShadow{};
    Extent2D              viewExtent{};
    AttachmentDescription colorAttachment{};
    AttachmentDescription normalAttachment{};
    AttachmentDescription depthAttachment{};
    AttachmentDescription entityIdAttachment{};
    Rect2D                renderArea{};
};

struct BuildInputs
{
    RenderGraph*                                     graph               = nullptr;
    RenderStageContext*                              stageCtx            = nullptr;
    ForwardFrameResourceSet::Binding                 frameBinding        = {};
    const RenderTargetSpec*                    viewRTSpec      = nullptr;
    std::vector<ForwardDirectionGizmoInput>          directionGizmos     = {};
    ForwardViewStage::PassContext*               viewPassContext = nullptr;
    FrameContext*                                    postContext         = nullptr;
    bool                                             bEnableShadow       = false;
    /// Whether this frame hands its transient debug targets (the opaque pass's
    /// normals) to a reader outside the graph.
    bool                                             bExportDebugTargets = false;
    /// What the View's shadow preparation produced; invalid means no shadow
    /// passes for this View, so the stage never has to remember one.
    ShadowPreparedView                               shadowPrepared      = {};
    bool                                             bPostprocessOutputIsSRGB = false;
    uint64_t                                         viewId              = 0;
    const ForwardFrameResourceSet::ViewResources*    viewResources       = nullptr;
    const ViewTargetLease*                           targets             = nullptr;
    std::optional<RGPassHandle>                      familyPredecessor   = std::nullopt;
    /// The frame recording this View is built into: where a screen-space effect
    /// takes its per-View UBO slices and descriptor sets, exactly like the
    /// pipeline's own stages do.
    FrameRecording*                                  submission          = nullptr;
};

struct Dependencies
{
    ForwardViewStage* viewStage = nullptr;
    Sprite2DStage*    spriteStage = nullptr;
    EntityIdPass* entityIdPass  = nullptr;    /// The normal-line pass and the settings it draws with. Off means the pass is not appended.
    DebugNormalPass*      debugNormalPass = nullptr;
    DebugNormalSettings   debugNormalSettings{};
    PostProcessingStage*  postProcessStage = nullptr;
    /// The pipeline's AfterLighting seam, or null for a pipeline that runs no
    /// screen-space effects. The effects run once per View between the opaque
    /// pass and everything drawn on top of the colour.
    ScreenSpaceEffectRegistry* screenSpaceEffects = nullptr;
};

[[nodiscard]] ViewGraphResources createViewResources(
    RenderGraph& graph,
    const RenderTargetSpec& viewRTSpec,
    std::optional<RGTextureHandle> shadowDepth,
    std::optional<RGTextureHandle> pointShadow,
    std::optional<RGTextureHandle> spotShadow,
    uint64_t viewId,
    const ViewTargetLease& targets);

/// Appends the View's passes and advances the colour stream past the opaque
/// pass: a screen-space effect registered at AfterLighting may replace the
/// colour, and everything drawn on top of it (skybox, transparent) as well as
/// the postprocess input has to read the replacement.
void appendViewPasses(RenderGraph& graph,
                      const Dependencies& deps,
                      const BuildInputs& inputs,
                      const ViewGraphResources& resources,
                      RGTextureHandle& colorStream);

void appendPostprocessPasses(RenderGraph& graph,
                             const Dependencies& deps,
                             const BuildInputs& inputs,
                             const ViewGraphResources& resources,
                             RGTextureHandle colorStream);

/// Publish this View's outputs. bExportDebugTargets additionally publishes the
/// opaque pass's normals -- a graph transient, so it is handed out only on the
/// frames a reader asked for it.
void exportGraphOutputs(RenderGraph& graph,
                        const ViewGraphResources& resources,
                        RGTextureHandle colorStream,
                        uint64_t viewId,
                        bool bExportDebugTargets = false);

} // namespace forward_frame_graph

} // namespace ya
