#include "Render3D/Forward/ForwardViewStage.h"

#include "ECS/Component/3D/SkyboxComponent.h"
#include "ECS/Component/Mesh/MeshRendererComponent.h"
#include "Render3D/EnvironmentLighting/EnvironmentLightingProcessor.h"
#include "RHI/Backend/Vulkan/VulkanRender.h"
#include "RHI/Core/Buffer.h"
#include "RHI/Core/RenderResourceFactory.h"
#include "RHI/Core/Swapchain.h"
#include "RHI/Render.h"
#include "Resource/Mesh/PrimitiveMeshCache.h"
#include "Scene/Core/Scene.h"

namespace ya
{

// ═══════════════════════════════════════════════════════════════════════
// Common vertex attributes
// ═══════════════════════════════════════════════════════════════════════

static const std::vector<VertexAttribute> kSkinningVertexAttributes = {
    {.bufferSlot = 1, .location = 4, .format = EVertexAttributeFormat::Int32x4, .offset = offsetof(ya::SkeletonMeshVertex, boneIDs)},
    {.bufferSlot = 1, .location = 5, .format = EVertexAttributeFormat::Float4, .offset = offsetof(ya::SkeletonMeshVertex, weights)},
};

// ═══════════════════════════════════════════════════════════════════════
// Init
// ═══════════════════════════════════════════════════════════════════════

void ForwardViewStage::init(IRender* render)
{
    // Stub — use initWithDesc() instead.
    _render = render;
}

void ForwardViewStage::initWithDesc(const InitDesc& desc)
{
    _render                                   = desc.render;
    _skinningDSL                              = desc.skinningDSL;
    _depthBufferShadowDS                      = desc.depthBufferShadowDS;
    _shadowState                              = desc.shadowState;

    _litPasses.init(ForwardLitPasses::InitDesc{
        .render = desc.render,
        .renderPass = desc.renderPass,
        .pipelineRenderingInfo = desc.pipelineRenderingInfo,
        .shadowState = desc.shadowState,
        .skinningDSL = _skinningDSL,
        .shadowDSL   = desc.shadowDSL,
    });
    _unlitPass.init(ForwardUnlitPass::InitDesc{
        .render = desc.render,
        .renderPass = desc.renderPass,
        .pipelineRenderingInfo = desc.pipelineRenderingInfo,
        .skinningDSL = _skinningDSL,
    });
    _auxPasses.init(ForwardViewAuxPasses::InitDesc{
        .render = desc.render,
        .renderPass = desc.renderPass,
        .pipelineRenderingInfo = desc.pipelineRenderingInfo,
        .skyboxFrameDSL = desc.skyboxFrameDSL,
    });
}

void ForwardViewStage::refreshPipelineFormats(const RenderAttachmentFormats& formats, EFormat::T normalFormat)
{
    if (!formats.hasColor()) {
        return;
    }

    _litPasses.refreshPipelineFormats(formats, normalFormat);
    _unlitPass.refreshPipelineFormats(formats, normalFormat);
    _auxPasses.refreshPipelineFormats(formats, normalFormat);
}

ForwardFrameLayouts ForwardViewStage::getFrameLayouts() const
{
    ForwardFrameLayouts layouts = _litPasses.getFrameLayouts();
    layouts.unlitFrame           = _unlitPass.getFrameLayout();
    return layouts;
}

void ForwardViewStage::setDepthBufferShadowDescriptorSet(DescriptorSetHandle depthBufferShadowDS)
{
    _depthBufferShadowDS = depthBufferShadowDS;
}

// ═══════════════════════════════════════════════════════════════════════
// Destroy
// ═══════════════════════════════════════════════════════════════════════

void ForwardViewStage::destroy()
{
    _litPasses.destroy();
    _unlitPass.destroy();
    _auxPasses.destroy();
    _skinningDSL.reset();

    _render = nullptr;
}

// ═══════════════════════════════════════════════════════════════════════
// Prepare
// ═══════════════════════════════════════════════════════════════════════

void ForwardViewStage::prepare(const RenderStageContext& ctx)
{
    _litPasses.beginFrame();
    _unlitPass.beginFrame();
    _auxPasses.beginFrame();

    if (!ctx.frameData) return;

    _framePayloads = {};
    _litPasses.prepare(ctx, _framePayloads.lit);
    _unlitPass.prepare(ctx, _framePayloads.lit.unlitFrame);
    _auxPasses.prepare(ctx, _framePayloads.skyboxFrame);
}

// ═══════════════════════════════════════════════════════════════════════
// Execute
// ═══════════════════════════════════════════════════════════════════════

void ForwardViewStage::execute(const RenderStageContext& ctx)
{
    // Conformance stub: the top-level Forward graph calls the per-pass
    // overloads (FG-702) with an explicit current-flight binding. A bare
    // IRenderStage execute has no binding and must not hide the pass order.
    YA_CORE_WARN("ForwardViewStage::execute(ctx) is a conformance stub; graph passes must use the per-pass overloads");
}

void ForwardViewStage::executeSkybox(const RenderStageContext& ctx,
                                         const ForwardFrameResourceSet::Binding& binding,
                                         const PassContext* snapshot)
{
    if (!ctx.cmdBuf || !ctx.frameData) return;

    auto passCtx = snapshot ? *snapshot : buildPassContext(ctx);
    passCtx.skyboxFrameDescriptorSet = binding.skyboxFrameDescriptorSet;
    executePass(EPass::Skybox, passCtx);
}

void ForwardViewStage::executePBR(const RenderStageContext& ctx,
                                      const ForwardFrameResourceSet::Binding& binding,
                                      const PassContext* snapshot)
{
    if (!ctx.cmdBuf || !ctx.frameData) return;

    auto passCtx = snapshot ? *snapshot : buildPassContext(ctx);
    passCtx.skinningDescriptorSet   = binding.skinningDescriptorSet;
    passCtx.pbrFrameDescriptorSet   = binding.pbrFrameDescriptorSet;
    executePass(EPass::PBR, passCtx);
}

void ForwardViewStage::executePhong(const RenderStageContext& ctx,
                                        const ForwardFrameResourceSet::Binding& binding,
                                        const PassContext* snapshot)
{
    if (!ctx.cmdBuf || !ctx.frameData) return;

    auto passCtx = snapshot ? *snapshot : buildPassContext(ctx);
    passCtx.skinningDescriptorSet    = binding.skinningDescriptorSet;
    passCtx.phongFrameDescriptorSet  = binding.phongFrameDescriptorSet;
    executePass(EPass::Phong, passCtx);
}

void ForwardViewStage::executeUnlit(const RenderStageContext& ctx,
                                        const ForwardFrameResourceSet::Binding& binding,
                                        const PassContext* snapshot)
{
    if (!ctx.cmdBuf || !ctx.frameData) return;

    auto passCtx = snapshot ? *snapshot : buildPassContext(ctx);
    passCtx.skinningDescriptorSet   = binding.skinningDescriptorSet;
    passCtx.unlitFrameDescriptorSet = binding.unlitFrameDescriptorSet;
    executePass(EPass::Unlit, passCtx);
}

void ForwardViewStage::executeTransparent(const RenderStageContext& ctx,
                                          const ForwardFrameResourceSet::Binding& binding,
                                          const PassContext* snapshot)
{
    if (!ctx.cmdBuf || !ctx.frameData) return;

    auto passCtx = snapshot ? *snapshot : buildPassContext(ctx);
    passCtx.skinningDescriptorSet    = binding.skinningDescriptorSet;
    passCtx.pbrFrameDescriptorSet    = binding.pbrFrameDescriptorSet;
    passCtx.phongFrameDescriptorSet  = binding.phongFrameDescriptorSet;
    passCtx.unlitFrameDescriptorSet  = binding.unlitFrameDescriptorSet;

    _litPasses.drawTransparentPBR(makePBRDrawContext(passCtx));
    _litPasses.drawTransparentPhong(makePhongDrawContext(passCtx));
    _unlitPass.drawTransparent(makeUnlitDrawContext(passCtx));
}

void ForwardViewStage::executeSimple(const RenderStageContext& ctx, const PassContext* snapshot)
{
    if (!ctx.cmdBuf || !ctx.frameData) return;

    auto passCtx = snapshot ? *snapshot : buildPassContext(ctx);
    executePass(EPass::Simple, passCtx);
}

void ForwardViewStage::executeDirection(const RenderStageContext& ctx,
                                            std::vector<ForwardDirectionGizmoInput> directionGizmos,
                                            const PassContext* snapshot)
{
    if (!ctx.cmdBuf || !ctx.frameData) return;

    auto passCtx = snapshot ? *snapshot : buildPassContext(ctx);
    passCtx.directionGizmos = std::move(directionGizmos);
    executePass(EPass::DirectionOverlay, passCtx);
}

void ForwardViewStage::executeDebug(const RenderStageContext& ctx, const PassContext* snapshot)
{
    if (!ctx.cmdBuf || !ctx.frameData) return;

    auto passCtx = snapshot ? *snapshot : buildPassContext(ctx);
    executePass(EPass::Debug, passCtx);
}

ForwardViewStage::PassContext ForwardViewStage::buildPassContext(const RenderStageContext& ctx)
{
    // The View's own scene resources, resolved before recording began. Reading
    // them here means this pass binds what the View declared, not what some
    // owner answers to "which Scene is current".
    const RenderViewSceneResources& sceneResources =
        ctx.frameData ? ctx.frameData->sceneResources : RenderViewSceneResources{};
    auto* activeScene  = ctx.derivedScene;
    auto* envProcessor = sceneResources.environmentLighting;
    return PassContext{
        .stageCtx = ctx,
        .activeScene = activeScene,
        .environmentLightingProcessor = envProcessor,
        .sceneEnvironmentLightingDescriptorSet = sceneResources.environmentLightingDescriptorSet,
        .skybox = buildSkyboxInput(activeScene, envProcessor, sceneResources),
        .debugDraw = buildDebugDrawInput(ctx.frameData),
    };
}

ForwardViewStage::PassContext::SkyboxInput ForwardViewStage::buildSkyboxInput(
    Scene* activeScene,
    EnvironmentLightingProcessor* envProcessor,
    const RenderViewSceneResources& sceneResources) const
{
    PassContext::SkyboxInput input{};
    if (!activeScene) {
        return input;
    }

    input.descriptorSet = sceneResources.skyboxDescriptorSet;
    if (!envProcessor) {
        return input;
    }

    const auto* skyboxState = envProcessor->findFirstSceneSkyboxState(activeScene);
    if (!skyboxState || !skyboxState->hasRenderableCubemap()) {
        return input;
    }

    input.mesh = PrimitiveMeshCache::get().getMesh(EPrimitiveGeometry::Cube);
    for (const auto& [entity, skybox, mesh] : activeScene->getRegistry().view<SkyboxComponent, MeshRendererComponent>().each()) {
        (void)entity;
        (void)skybox;
        if (mesh.isMeshResolved() && mesh.getMesh()) {
            input.mesh = mesh.getMesh();
        }
        break;
    }
    input.bAvailable = input.descriptorSet && input.mesh;
    return input;
}

ForwardViewStage::PassContext::DebugDrawInput ForwardViewStage::buildDebugDrawInput(
    const ViewRenderData* frameData) const
{
    PassContext::DebugDrawInput input{};
    if (!frameData) {
        return input;
    }

    const auto appendBucket = [&input](DrawCandidateView items, bool bSkinned)
    {
        if (items.empty()) {
            return;
        }
        YA_CORE_ASSERT(input.count < input.buckets.size(), "Forward debug bucket inventory overflow");
        input.buckets[input.count++] = {
            .items    = items,
            .bSkinned = bSkinned,
        };
        input.bHasDraws = true;
    };

    appendBucket(frameData->drawBuckets.staticMeshes.pbrDrawItems, false);
    appendBucket(frameData->drawBuckets.staticMeshes.phongDrawItems, false);
    appendBucket(frameData->drawBuckets.staticMeshes.unlitDrawItems, false);
    appendBucket(frameData->drawBuckets.staticMeshes.simpleDrawItems, false);
    appendBucket(frameData->drawBuckets.staticMeshes.fallbackDrawItems, false);
    appendBucket(frameData->drawBuckets.skinnedMeshes.pbrDrawItems, true);
    appendBucket(frameData->drawBuckets.skinnedMeshes.phongDrawItems, true);
    appendBucket(frameData->drawBuckets.skinnedMeshes.unlitDrawItems, true);
    appendBucket(frameData->drawBuckets.skinnedMeshes.simpleDrawItems, true);
    appendBucket(frameData->drawBuckets.skinnedMeshes.fallbackDrawItems, true);
    return input;
}

ForwardViewAuxPasses::DrawContext ForwardViewStage::makeAuxDrawContext(
    const PassContext& passCtx,
    bool               bIncludeSkybox,
    bool               bIncludeDebug,
    bool               bIncludeDirection) const
{
    return ForwardViewAuxPasses::DrawContext{
        .stageCtx = passCtx.stageCtx,
        .activeScene = passCtx.activeScene,
        .skybox = bIncludeSkybox ? passCtx.skybox : ForwardViewAuxPasses::DrawContext::SkyboxInput{},
        .debugDraw = bIncludeDebug ? passCtx.debugDraw : ForwardViewAuxPasses::DrawContext::DebugDrawInput{},
        .directionGizmos = bIncludeDirection ? passCtx.directionGizmos : std::vector<ForwardDirectionGizmoInput>{},
        .skyboxFrameDescriptorSet = bIncludeSkybox ? passCtx.skyboxFrameDescriptorSet : nullptr,
        .debug = bIncludeDebug ? passCtx.debug : ForwardDebugPassBindings{},
        .bReverseViewportY = bReverseViewportY,
    };
}

ForwardLitPasses::DrawContext ForwardViewStage::makePBRDrawContext(const PassContext& passCtx) const
{
    return ForwardLitPasses::DrawContext{
        .stageCtx = passCtx.stageCtx,
        .environmentLightingDescriptorSet = passCtx.sceneEnvironmentLightingDescriptorSet,
        .depthBufferShadowDS = _depthBufferShadowDS,
        .skinningDS = passCtx.skinningDescriptorSet,
        .pbrFrameDescriptorSet = passCtx.pbrFrameDescriptorSet,
        .bReverseViewportY = bReverseViewportY,
    };
}

ForwardLitPasses::DrawContext ForwardViewStage::makePhongDrawContext(const PassContext& passCtx) const
{
    return ForwardLitPasses::DrawContext{
        .stageCtx = passCtx.stageCtx,
        .skyboxDescriptorSet = passCtx.skybox.descriptorSet,
        .depthBufferShadowDS = _depthBufferShadowDS,
        .skinningDS = passCtx.skinningDescriptorSet,
        .phongFrameDescriptorSet = passCtx.phongFrameDescriptorSet,
        .bReverseViewportY = bReverseViewportY,
    };
}

ForwardUnlitPass::DrawContext ForwardViewStage::makeUnlitDrawContext(const PassContext& passCtx) const
{
    return ForwardUnlitPass::DrawContext{
        .stageCtx = passCtx.stageCtx,
        .skinningDS = passCtx.skinningDescriptorSet,
        .unlitFrameDescriptorSet = passCtx.unlitFrameDescriptorSet,
        .bReverseViewportY = bReverseViewportY,
    };
}

void ForwardViewStage::executePass(EPass pass, const PassContext& passCtx)
{
    switch (pass) {
        case EPass::Skybox:
            _auxPasses.drawSkybox(makeAuxDrawContext(passCtx, true));
            break;
        case EPass::PBR:
            _litPasses.drawPBR(makePBRDrawContext(passCtx));
            break;
        case EPass::Phong:
            _litPasses.drawPhong(makePhongDrawContext(passCtx));
            break;
        case EPass::Unlit:
            _unlitPass.draw(makeUnlitDrawContext(passCtx));
            break;
        case EPass::Simple:
            _auxPasses.drawSimple(makeAuxDrawContext(passCtx));
            break;
        case EPass::DirectionOverlay:
            _auxPasses.drawDirectionOverlay(makeAuxDrawContext(passCtx, false, false, true));
            break;
        case EPass::Debug:
            _auxPasses.drawDebug(makeAuxDrawContext(passCtx, false, true));
            break;
    }
}

// ═══════════════════════════════════════════════════════════════════════
// Shadow mapping toggle
// ═══════════════════════════════════════════════════════════════════════

void ForwardViewStage::applyShadowState(const ShadowRuntimeState& shadowState)
{
    _shadowState = shadowState;
    _litPasses.applyShadowState(shadowState);
}

} // namespace ya
