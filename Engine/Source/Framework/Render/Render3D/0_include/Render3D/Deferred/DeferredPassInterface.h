#pragma once

#include "Graph/RenderGraph.h"
#include "Render3D/Deferred/DeferredFrameGraphResources.h"
#include "Render3D/Deferred/DeferredFrameResourceSet.h"
#include "Render3D/Stage/IRenderStage.h"
#include "Render3D/Deferred/ViewOverlayStage.h"
#include "Render3D/Common/EnvironmentLightingSceneResources.h"

#include <cstdint>
#include <optional>

namespace ya
{

struct IDescriptorSet;

struct ViewTargetLease;
struct FrameContext;

/// Common inputs for most deferred passes: execution context, viewport geometry,
/// and the graph's resource bag. These travel together because they describe
/// "where this pass runs" rather than "what data it reads".
struct DeferredPassCommonInputs
{
    RenderGraph& graph;
    const RenderStageContext& stageCtx;
    Extent2D viewExtent{};
    uint64_t viewId = 0;
    DeferredFrameGraphResources& graphResources;
};

/// Optional resource inputs that specific passes may need. Each field defaults
/// to null/empty; a pass only reads what it uses. This is a bag, not a type
/// hierarchy: adding a new resource does not create a new pass interface type.
struct DeferredPassResourceInputs
{
    // Frame-level descriptor resources, bound by passes that sample GBuffer or
    // write to View attachments (GBuffer, Light, EntityId).
    const DeferredFrameResourceSet::Binding* frameBinding = nullptr;

    // View-persistent resources (color/depth images held across frames), needed
    // by passes that import or export the View's display output (Light, Sprite,
    // Bloom, EntityId).
    const DeferredFrameResourceSet::ViewResources* viewResources = nullptr;

    // Leased render targets for this View, carrying the allocation generation;
    // used by passes that create or import the View's attachments
    // (CreateAttachment, Bloom).
    const ViewTargetLease* targets = nullptr;

    // Post-processing frame state (bloom settings, grading), shared between
    // Bloom and Postprocess passes.
    FrameContext* postContext = nullptr;

    // Overlay inputs (skybox mesh/DS, billboard quads), gathered before the
    // graph builds and consumed by Skybox, ForwardTransparent, EntityId.
    const ViewOverlayStage::FrameInputs* overlayInputs = nullptr;

    // Environment lighting scene resources (IBL cubemap, irradiance SH), bound
    // by the Light pass when the scene has IBL enabled.
    const EnvironmentLightingSceneResources* environmentLighting = nullptr;
    DescriptorSetHandle environmentLightingDS{};

    // Dependency on a prior pass in the same family, used by GBuffer to ensure
    // shadow maps are ready before opaque geometry runs.
    std::optional<RGPassHandle> familyPredecessor{};

    // Control flags for conditional pass execution.
    bool bUseSSAO = false;
};

/// A pass's outputs: graph handles it published and pass handles the scheduler
/// may need as dependencies. Most passes write to transient attachments already
/// tracked in `DeferredFrameGraphResources`, so this remains minimal.
struct DeferredPassOutputs
{
    // The graph pass this builder recorded; the scheduler can use it as a
    // dependency when ordering subsequent passes.
    RGPassHandle passHandle{};

    // Exported texture handles for passes that publish debug outputs or
    // intermediate results the pipeline reads back (e.g., SSAO, Bloom extract).
    // Most passes leave this empty.
    std::vector<RGTextureHandle> exports{};
};

/// Signature for a standard deferred pass builder function: takes common inputs
/// and optional resources, records its work into the graph, and returns outputs
/// (usually just the pass handle).
///
/// This is not a virtual interface: each pass is still a named function on
/// DeferredRenderPipeline, but now they share a calling convention. The
/// pipeline's recordViewFrame() builds the input structs and calls them in
/// sequence, so adding a new pass means:
/// 1. Write the buildXxxPass() function with this signature
/// 2. Add the call in recordViewFrame() where it belongs in the ordering
/// 3. Populate the PassResourceInputs fields that pass needs
///
/// Example:
/// ```cpp
/// DeferredPassOutputs DeferredRenderPipeline::buildGBufferPass(
///     const DeferredPassCommonInputs& common,
///     const DeferredPassResourceInputs& resources)
/// {
///     // Read: resources.frameBinding, resources.familyPredecessor
///     // Write: GBuffer attachments into common.graphResources
///     return {.passHandle = ...};
/// }
/// ```
using DeferredPassBuilderFn = DeferredPassOutputs (*)(
    const DeferredPassCommonInputs& common,
    const DeferredPassResourceInputs& resources);

} // namespace ya
