#include "Render3D/Forward/ForwardFrameGraphPasses.h"

#include "Graph/RenderGraphImportUtils.h"
#include "RHI/Core/RenderTargetSpec.h"
#include "Render3D/Common/DebugNormalPass.h"
#include "Render3D/Common/EntityIdPass.h"
#include "Render3D/Common/PostProcessingStage.h"
#include "Render3D/Common/Sprite2DStage.h"
#include "Render3D/Common/ViewGraphName.h"
#include "Render3D/Debug/DebugExport.h"
#include "Render3D/Common/ViewPassResources.h"
#include "Render3D/Common/ViewTargetStore.h"
#include "Render3D/ScreenSpace/ScreenSpaceEffect.h"

#include <string>
#include <string_view>
#include <utility>

namespace ya::forward_frame_graph
{

namespace
{

constexpr std::string_view kTopologyPassOpaque      = "Forward Opaque";
constexpr std::string_view kTopologyPassSkybox      = "Forward Skybox";
constexpr std::string_view kTopologyPassTransparent = "Forward Transparent";
struct OpaquePassParams
{
    RGTextureHandle                    viewColor{};
    /// Second color target: world normal, so the AfterLighting seam has a real
    /// normal on the forward path.
    RGTextureHandle                    viewNormal{};
    RGTextureHandle                    viewDepth{};
    Rect2D                             renderArea{};
    uint32_t                           layerCount = 1;
    EImageLayout::T                    finalLayout = EImageLayout::ColorAttachmentOptimal;
    std::vector<ForwardDirectionGizmoInput> directionGizmos{};
};

struct SkyboxPassParams
{
    RGTextureHandle viewColor{};
    RGTextureHandle viewDepth{};
    Rect2D          renderArea{};
    uint32_t        layerCount = 1;
    EImageLayout::T finalLayout = EImageLayout::ColorAttachmentOptimal;
};

struct EntityIdPassParams
{
    RGTextureHandle viewColor{};
    RGTextureHandle viewDepth{};
    Rect2D          renderArea{};
    uint32_t        layerCount = 1;
    EImageLayout::T finalLayout = EImageLayout::ColorAttachmentOptimal;
};
/// Where the normal lines land: the frame colour and depth, loaded rather than cleared, because
/// the lines are drawn over the lit image instead of replacing it.
struct DebugNormalsPassParams
{
    RGTextureHandle viewColor{};
    RGTextureHandle viewDepth{};
    Rect2D          renderArea{};
    uint32_t        layerCount = 1;
    EImageLayout::T finalLayout = EImageLayout::ColorAttachmentOptimal;
};

struct TransparentPassParams
{
    RGTextureHandle viewColor{};
    RGTextureHandle viewDepth{};
    Rect2D          renderArea{};
    uint32_t        layerCount = 1;
    EImageLayout::T finalLayout = EImageLayout::ColorAttachmentOptimal;
};

struct SpritePassParams
{
    RGTextureHandle        viewColor{};
    RGTextureHandle        viewDepth{};
    Rect2D                 renderArea{};
    Sprite2DPassBindings   bindings{};
};

struct ViewPassParams
{
    OpaquePassParams      opaque{};
    SkyboxPassParams      skybox{};
    TransparentPassParams transparent{};
    EntityIdPassParams    entityId{};
    DebugNormalsPassParams debugNormals{};
};

AttachmentDescription makeEntityIdAttachmentDesc()
{
    return AttachmentDescription{
        .format   = EFormat::R32_UINT,
        .samples  = ESampleCount::Sample_1,
        .loadOp   = EAttachmentLoadOp::Clear,
        .storeOp  = EAttachmentStoreOp::Store,
        .finalLayout = EImageLayout::ColorAttachmentOptimal,
        .usage    = EImageUsage::ColorAttachment | EImageUsage::TransferSrc,
    };
}

AttachmentDescription makeNormalAttachmentDesc()
{
    return AttachmentDescription{
        .format   = forward_graph::viewNormalFormat,
        .samples  = ESampleCount::Sample_1,
        .loadOp   = EAttachmentLoadOp::Clear,
        .storeOp  = EAttachmentStoreOp::Store,
        .finalLayout = EImageLayout::ShaderReadOnlyOptimal,
        .usage    = EImageUsage::ColorAttachment | EImageUsage::Sampled,
    };
}

ViewPassParams buildViewPassParams(const BuildInputs& inputs,
                                           const ViewGraphResources& resources)
{
    return ViewPassParams{
        .opaque = {
            .viewColor   = resources.color,
            .viewNormal  = resources.normals,
            .viewDepth   = resources.depth,
            .renderArea      = resources.renderArea,
            .layerCount      = 1,
            .finalLayout     = EImageLayout::ColorAttachmentOptimal,
            .directionGizmos = inputs.directionGizmos,
        },
        .skybox = {
            .viewColor = resources.color,
            .viewDepth = resources.depth,
            .renderArea    = resources.renderArea,
            .layerCount    = 1,
            .finalLayout   = EImageLayout::ColorAttachmentOptimal,
        },
        .transparent = {
            .viewColor = resources.color,
            .viewDepth = resources.depth,
            .renderArea    = resources.renderArea,
            .layerCount    = 1,
            .finalLayout   = EImageLayout::ColorAttachmentOptimal,
        },
        .entityId = {
            .viewColor = resources.entityId,
            .viewDepth = resources.depth,
            .renderArea    = resources.renderArea,
            .layerCount    = 1,
            .finalLayout   = EImageLayout::ColorAttachmentOptimal,
        },        .debugNormals = {
            .viewColor = resources.color,
            .viewDepth = resources.depth,
            .renderArea    = resources.renderArea,
            .layerCount    = 1,
            .finalLayout   = EImageLayout::ColorAttachmentOptimal,
        },
    };
}

void appendOpaquePass(RenderGraph& graph,
                      const Dependencies& deps,
                      const BuildInputs& inputs,
                      const ViewGraphResources& resources,
                      OpaquePassParams params)
{
    [[maybe_unused]] const auto pass = graph.addPass(
        makeViewGraphName(kTopologyPassOpaque, inputs.viewId),
        [&params, &resources, predecessor = inputs.familyPredecessor](RGPassBuilder& passBuilder) {
            if (predecessor.has_value()) {
                passBuilder.dependsOn(*predecessor);
            }
            if (resources.shadowDepth.has_value()) {
                passBuilder.read(*resources.shadowDepth);
            }
            if (resources.pointShadow.has_value()) {
                passBuilder.read(*resources.pointShadow);
            }
            if (resources.spotShadow.has_value()) {
                passBuilder.read(*resources.spotShadow);
            }
            passBuilder.declareRaster({
                .renderArea = params.renderArea,
                .layerCount = params.layerCount,
                .colors = {
                    {
                        .color       = params.viewColor,
                        .clearValue  = ClearValue::black(),
                        .loadOp      = resources.colorAttachment.loadOp,
                        .storeOp     = resources.colorAttachment.storeOp,
                        .finalLayout = params.finalLayout,
                    },
                    {
                        // Cleared to zero: a fragment that writes no normal (the
                        // simple/debug overlays) leaves a normal the effect
                        // rejects instead of a stale one from a previous frame.
                        .color       = params.viewNormal,
                        .clearValue  = ClearValue(0.0f, 0.0f, 0.0f, 0.0f),
                        .loadOp      = resources.normalAttachment.loadOp,
                        .storeOp     = resources.normalAttachment.storeOp,
                        .finalLayout = resources.normalAttachment.finalLayout,
                    },
                },
                .depth = RGDepthAttachmentDesc{
                    .depth       = params.viewDepth,
                    .clearValue  = ClearValue(1.0f, 0),
                    .loadOp      = resources.depthAttachment.loadOp,
                    .storeOp     = resources.depthAttachment.storeOp,
                    .finalLayout = resources.depthAttachment.finalLayout,
                },
            });
        },
        [stage = deps.viewStage,
         stageCtx = inputs.stageCtx,
         frameBinding = inputs.frameBinding,
         directionGizmos = std::move(params.directionGizmos),
         passContext = inputs.viewPassContext](RGRenderContext& rgCtx) mutable {
            const auto viewExtent = rgCtx.getRasterPassExecutionParams().getRenderExtent();
            rgCtx.beginDeclaredRasterRendering();
            stageCtx->viewExtent = viewExtent;
            stage->executePBR(*stageCtx, frameBinding, passContext);
            stage->executePhong(*stageCtx, frameBinding, passContext);
            stage->executeUnlit(*stageCtx, frameBinding, passContext);
            stage->executeSimple(*stageCtx, passContext);
            stage->executeDirection(*stageCtx, std::move(directionGizmos), passContext);
            stage->executeDebug(*stageCtx, passContext);
            rgCtx.endRendering();
        });
}

void appendSkyboxPass(RenderGraph& graph,
                      const Dependencies& deps,
                      const BuildInputs& inputs,
                      const ViewGraphResources& resources,
                      SkyboxPassParams params)
{
    [[maybe_unused]] const auto pass = graph.addPass(
        makeViewGraphName(kTopologyPassSkybox, inputs.viewId),
        [&params, &resources](RGPassBuilder& passBuilder) {
            passBuilder.declareRaster({
                .renderArea = params.renderArea,
                .layerCount = params.layerCount,
                .colors = {{
                    .color       = params.viewColor,
                    .loadOp      = EAttachmentLoadOp::Load,
                    .storeOp     = EAttachmentStoreOp::Store,
                    .finalLayout = params.finalLayout,
                }},
                .depth = RGDepthAttachmentDesc{
                    .depth       = params.viewDepth,
                    .loadOp      = EAttachmentLoadOp::Load,
                    .storeOp     = EAttachmentStoreOp::Store,
                    .finalLayout = resources.depthAttachment.finalLayout,
                },
            });
        },
        [stage = deps.viewStage,
         stageCtx = inputs.stageCtx,
         frameBinding = inputs.frameBinding,
         passContext = inputs.viewPassContext](RGRenderContext& rgCtx) {
            const auto viewExtent = rgCtx.getRasterPassExecutionParams().getRenderExtent();
            rgCtx.beginDeclaredRasterRendering();
            stageCtx->viewExtent = viewExtent;
            stage->executeSkybox(*stageCtx, frameBinding, passContext);
            rgCtx.endRendering();
        });
}

void appendTransparentPass(RenderGraph& graph,
                           [[maybe_unused]] const Dependencies& deps,
                           const BuildInputs& inputs,
                           const ViewGraphResources& resources,
                           TransparentPassParams params)
{
    [[maybe_unused]] const auto pass = graph.addPass(
        makeViewGraphName(kTopologyPassTransparent, inputs.viewId),
        [&params, &resources](RGPassBuilder& passBuilder) {
            passBuilder.declareRaster({
                .renderArea = params.renderArea,
                .layerCount = params.layerCount,
                .colors = {{
                    .color       = params.viewColor,
                    .loadOp      = EAttachmentLoadOp::Load,
                    .storeOp     = EAttachmentStoreOp::Store,
                    .finalLayout = params.finalLayout,
                }},
                .depth = RGDepthAttachmentDesc{
                    .depth       = params.viewDepth,
                    .loadOp      = EAttachmentLoadOp::Load,
                    .storeOp     = EAttachmentStoreOp::Store,
                    .finalLayout = resources.depthAttachment.finalLayout,
                },
            });
        },
        [stage = deps.viewStage,
         stageCtx = inputs.stageCtx,
         frameBinding = inputs.frameBinding,
         passContext = inputs.viewPassContext](RGRenderContext& rgCtx) {
            const auto viewExtent = rgCtx.getRasterPassExecutionParams().getRenderExtent();
            rgCtx.beginDeclaredRasterRendering();
            stageCtx->viewExtent = viewExtent;
            stage->executeTransparent(*stageCtx, frameBinding, passContext);
            rgCtx.endRendering();
        });
}

void appendDebugNormalsPass(RenderGraph& graph,
                            const Dependencies& deps,
                            const BuildInputs& inputs,
                            const ViewGraphResources& resources,
                            DebugNormalsPassParams params)
{
    // Off means no pass at all: the frame stays identical to one recorded without this feature,
    // which a pass that draws nothing would not guarantee.
    if (deps.debugNormalPass == nullptr || !deps.debugNormalSettings.bEnabled || !params.viewColor.isValid()) {
        return;
    }

    [[maybe_unused]] const auto pass = graph.addPass(
        makeViewGraphName("Forward DebugNormals", inputs.viewId),
        [&params, &resources](RGPassBuilder& passBuilder) {
            passBuilder.declareRaster({
                .renderArea = params.renderArea,
                .layerCount = params.layerCount,
                .colors = {{
                    .color       = params.viewColor,
                    .loadOp      = EAttachmentLoadOp::Load,
                    .storeOp     = EAttachmentStoreOp::Store,
                    .finalLayout = params.finalLayout,
                }},
                .depth = RGDepthAttachmentDesc{
                    .depth       = params.viewDepth,
                    .loadOp      = EAttachmentLoadOp::Load,
                    .storeOp     = EAttachmentStoreOp::Store,
                    .finalLayout = resources.depthAttachment.finalLayout,
                },
            });
        },
        [debugNormalPass = deps.debugNormalPass,
         settings = deps.debugNormalSettings,
         stageCtx = inputs.stageCtx,
         frameBinding = inputs.frameBinding,
         bindings = inputs.viewResources ? inputs.viewResources->debugNormals : DebugNormalPassBindings{}](
            RGRenderContext& rgCtx) {
            const auto viewExtent = rgCtx.getRasterPassExecutionParams().getRenderExtent();
            rgCtx.beginDeclaredRasterRendering();
            stageCtx->viewExtent = viewExtent;
            if (stageCtx->frameData) {
                debugNormalPass->execute(&rgCtx.getCommandBuffer(),
                                         viewExtent.width,
                                         viewExtent.height,
                                         stageCtx->frameData->viewProjection,
                                         *stageCtx->frameData,
                                         frameBinding.skinningDescriptorSet,
                                         bindings,
                                         settings);
            }
            rgCtx.endRendering();
        });
}

void appendEntityIdPass(RenderGraph& graph,
                        const Dependencies& deps,
                        const BuildInputs& inputs,
                        const ViewGraphResources& resources,
                        EntityIdPassParams params)
{
    [[maybe_unused]] const auto pass = graph.addPass(
        makeViewGraphName("Forward EntityId", inputs.viewId),
        [&params, &resources](RGPassBuilder& passBuilder) {
            passBuilder.declareRaster({
                .renderArea = params.renderArea,
                .layerCount = params.layerCount,
                .colors = {{
                    .color       = params.viewColor,
                    .clearValue  = ClearValue(0.0f, 0.0f, 0.0f, 0.0f),
                    .loadOp      = resources.entityIdAttachment.loadOp,
                    .storeOp     = resources.entityIdAttachment.storeOp,
                    .finalLayout = params.finalLayout,
                }},
                .depth = RGDepthAttachmentDesc{
                    .depth       = params.viewDepth,
                    .loadOp      = EAttachmentLoadOp::Load,
                    .storeOp     = EAttachmentStoreOp::Store,
                    .finalLayout = resources.depthAttachment.finalLayout,
                },
            });
        },
        [entityIdPass = deps.entityIdPass,
         stageCtx = inputs.stageCtx,
         frameBinding = inputs.frameBinding,
         entityIdBindings = inputs.viewResources ? inputs.viewResources->entityId : EntityIdPassBindings{}](RGRenderContext& rgCtx) {
            const auto viewExtent = rgCtx.getRasterPassExecutionParams().getRenderExtent();
            rgCtx.beginDeclaredRasterRendering();
            stageCtx->viewExtent = viewExtent;
            if (stageCtx->frameData) {
                entityIdPass->execute(&rgCtx.getCommandBuffer(),
                                      viewExtent.width,
                                      viewExtent.height,
                                      stageCtx->frameData->projection * stageCtx->frameData->view,
                                      stageCtx->frameData->view,
                                      *stageCtx->frameData,
                                      frameBinding.skinningDescriptorSet,
                                      entityIdBindings);
            }
            rgCtx.endRendering();
        });
}


} // namespace

ViewGraphResources createViewResources(RenderGraph&                   graph,
                                               const RenderTargetSpec& viewRTSpec,
                                               std::optional<RGTextureHandle> shadowDepth,
                                               std::optional<RGTextureHandle> pointShadow,
                                               std::optional<RGTextureHandle> spotShadow,
                                               [[maybe_unused]] uint64_t       viewId,
                                               const ViewTargetLease&         targets)
{
    const auto colorAttachment = viewRTSpec.attachments.colorAttach[0];
    const auto depthAttachment = *viewRTSpec.attachments.depthAttach;
    const auto importTarget = [&](EViewAttachment role, std::string_view label, EImageLayout::T finalLayout, EImageUsage::T usage) {
        auto target = targets.find(role);
        YA_CORE_ASSERT(target != nullptr, "Forward View target is missing role {}", static_cast<uint32_t>(role));
        return graph.importTexture(makeImportedTextureDesc(target, label, finalLayout, usage));
    };
    const auto color = importTarget(EViewAttachment::SceneColor, "ForwardView.Color", EImageLayout::ShaderReadOnlyOptimal, colorAttachment.usage);
    const RGTextureHandle resolve{};
    // The opaque pass's second target. A graph transient, not an imported View
    // attachment: nothing outside this frame reads a normal, and the graph can
    // only guarantee the transitions of a texture it creates itself. Deferred
    // carries its normals in a GBuffer it owns for the same reason.
    const auto normals = graph.createTexture(RGTextureDesc{
        .label  = "ForwardView.Normals",
        .format = forward_graph::viewNormalFormat,
        .extent = Extent3D{viewRTSpec.extent.width, viewRTSpec.extent.height, 1},
        .usage  = EImageUsage::ColorAttachment | EImageUsage::Sampled,
    });
    const auto depth = importTarget(EViewAttachment::SceneDepth, "ForwardView.Depth", EImageLayout::DepthStencilAttachmentOptimal, depthAttachment.usage);
    const auto entityIdAttachment = makeEntityIdAttachmentDesc();
    const auto normalAttachment   = makeNormalAttachmentDesc();
    const auto entityId = importTarget(EViewAttachment::EntityId, "ForwardView.EntityId", EImageLayout::ColorAttachmentOptimal, entityIdAttachment.usage);

    return ViewGraphResources{
        .color            = color,
        .normals          = normals,
        .resolve          = resolve,
        .depth            = depth,
        .entityId         = entityId,
        .display          = importTarget(EViewAttachment::DisplayColor, "ForwardView.Display", EImageLayout::ShaderReadOnlyOptimal, EImageUsage::ColorAttachment | EImageUsage::Sampled | EImageUsage::TransferSrc),
        .bloomExtract     = targets.find(EViewAttachment::BloomExtract) ? importTarget(EViewAttachment::BloomExtract, "ForwardView.BloomExtract", EImageLayout::ShaderReadOnlyOptimal, EImageUsage::ColorAttachment | EImageUsage::Sampled) : RGTextureHandle{},
        .bloomBlur        = targets.find(EViewAttachment::BloomBlur) ? importTarget(EViewAttachment::BloomBlur, "ForwardView.BloomBlur", EImageLayout::ShaderReadOnlyOptimal, EImageUsage::ColorAttachment | EImageUsage::Sampled) : RGTextureHandle{},
        .bloomComposite   = targets.find(EViewAttachment::BloomComposite) ? importTarget(EViewAttachment::BloomComposite, "ForwardView.BloomComposite", EImageLayout::ShaderReadOnlyOptimal, EImageUsage::ColorAttachment | EImageUsage::Sampled) : RGTextureHandle{},
        .shadowDepth      = shadowDepth,
        .pointShadow      = pointShadow,
        .spotShadow       = spotShadow,
        .viewExtent   = viewRTSpec.extent,
        .colorAttachment  = colorAttachment,
        .normalAttachment = normalAttachment,
        .depthAttachment  = depthAttachment,
        .entityIdAttachment = entityIdAttachment,
        .renderArea       = Rect2D{.pos = {0, 0}, .extent = viewRTSpec.extent.toVec2()},
    };
}

void appendSpritePass(RenderGraph& graph,
                      const Dependencies& deps,
                      const BuildInputs& inputs,
                      SpritePassParams params)
{
    (void)graph.addPass(
        makeViewGraphName("Forward Sprites", inputs.viewId),
        [&params](RGPassBuilder& passBuilder) {
            passBuilder.declareRaster({
                .renderArea = params.renderArea,
                .layerCount = 1,
                .colors = {{
                    .color       = params.viewColor,
                    .loadOp      = EAttachmentLoadOp::Load,
                    .storeOp     = EAttachmentStoreOp::Store,
                    .finalLayout = EImageLayout::ShaderReadOnlyOptimal,
                }},
                .depth = RGDepthAttachmentDesc{
                    .depth       = params.viewDepth,
                    .loadOp      = EAttachmentLoadOp::Load,
                    .storeOp     = EAttachmentStoreOp::Store,
                    .finalLayout = EImageLayout::ShaderReadOnlyOptimal,
                    .bReadOnly   = true,
                },
            });
        },
        [stageCtx = inputs.stageCtx, params, spriteStage = deps.spriteStage](RGRenderContext& rgCtx) {
            [[maybe_unused]] const auto rasterParams = rgCtx.getRasterPassExecutionParams();
            rgCtx.beginDeclaredRasterRendering();
            spriteStage->executeSprites(*stageCtx, params.bindings);
            rgCtx.endRendering();
        });
}

void appendViewPasses(RenderGraph& graph,
                      const Dependencies& deps,
                      const BuildInputs& inputs,
                      const ViewGraphResources& resources,
                      RGTextureHandle& colorStream)
{
    auto params = buildViewPassParams(inputs, resources);
    appendOpaquePass(graph, deps, inputs, resources, params.opaque);

    // AfterLighting: the effect reads the colour the opaque pass just wrote and
    // may hand back a replacement. The opaque pass also wrote world normals, so a
    // normal-aware effect reads a real normal instead of rebuilding one from the
    // depth gradient; effects that ignore it keep the old fallback.
    colorStream = resources.color;
    if (deps.screenSpaceEffects != nullptr && !deps.screenSpaceEffects->empty()) {
        ScreenSpaceEffectContext effectCtx{
            .graph      = graph,
            .stageCtx   = *inputs.stageCtx,
            .submission = inputs.submission,
            .viewId     = inputs.viewId,
            .viewExtent = resources.viewExtent,
            .color      = colorStream,
            .normals    = resources.normals,
            .depth      = resources.depth,
            // Every forward pass rasterizes through setViewportAndScissor(..,
            // bReverseViewportY), so the colour stream is "y up".
        };
        colorStream = deps.screenSpaceEffects->applyAfterLighting(effectCtx, colorStream);
    }

    // Everything drawn on top of the colour writes the stream the effect left,
    // otherwise the reflection would be overwritten by a skybox that rendered
    // into the original attachment.
    params.skybox.viewColor      = colorStream;
    params.transparent.viewColor = colorStream;

    appendSkyboxPass(graph, deps, inputs, resources, params.skybox);
    appendTransparentPass(graph, deps, inputs, resources, params.transparent);
    appendDebugNormalsPass(graph, deps, inputs, resources, params.debugNormals);
    if (deps.spriteStage && inputs.stageCtx && inputs.stageCtx->frameData &&
        !inputs.stageCtx->frameData->worldSprites.empty() && inputs.viewResources &&
        !inputs.viewResources->sprite.batches.empty()) {
        appendSpritePass(graph, deps, inputs, SpritePassParams{
            .viewColor  = colorStream,
            .viewDepth  = resources.depth,
            .renderArea = resources.renderArea,
            .bindings   = inputs.viewResources->sprite,
        });
    }
    appendEntityIdPass(graph, deps, inputs, resources, params.entityId);
}

void appendPostprocessPasses(RenderGraph&                  graph,
                             const Dependencies&           deps,
                             const BuildInputs&            inputs,
                             const ViewGraphResources& resources,
                             RGTextureHandle               colorStream)
{
    // Postprocess reads whatever the AfterLighting seam left as the colour.
    const auto postprocessInput = resources.resolve.isValid() ? resources.resolve : colorStream;
    const auto bloomComposite   = deps.postProcessStage->appendBloomGraphPasses(
        graph,
        postprocessInput,
        resources.viewExtent,
        inputs.postContext,
        inputs.viewId,
        inputs.viewResources ? inputs.viewResources->post.bloom : BloomPassBindings{},
        resources.bloomExtract,
        resources.bloomBlur,
        resources.bloomComposite);
    const auto finalizeInput = bloomComposite.isValid() ? bloomComposite : postprocessInput;
    [[maybe_unused]] const auto postprocessOutput = deps.postProcessStage->appendFinalizeGraphPasses(
        graph,
        PostProcessingStage::FinalizePassParams{
            .input         = finalizeInput,
            .output        = resources.display,
            .inputExtent   = resources.viewExtent,
            .bOutputIsSRGB = inputs.bPostprocessOutputIsSRGB,
            .postContext   = inputs.postContext,
            .viewId        = inputs.viewId,
            .toneMap       = inputs.viewResources ? inputs.viewResources->post.toneMap : ToneMapPassBindings{},
        });
}

void exportGraphOutputs(RenderGraph& graph,
                        const ViewGraphResources& resources,
                        RGTextureHandle colorStream,
                        uint64_t viewId,
                        bool bExportDebugTargets)
{
    graph.exportTexture(colorStream, makeViewGraphName(forward_graph_exports::viewColor, viewId));
    graph.exportTexture(resources.depth, makeViewGraphName(forward_graph_exports::viewDepth, viewId));
    graph.exportTexture(resources.entityId, makeViewGraphName(forward_graph_exports::entityId, viewId));
    // Not a View attachment: the opaque pass owns it for the frame, so it is
    // handed out only on the frames an inspector asked for it.
    (void)appendDebugExport(graph,
                            bExportDebugTargets,
                            resources.normals,
                            forward_graph_exports::viewNormals,
                            viewId);
}

} // namespace ya::forward_frame_graph
