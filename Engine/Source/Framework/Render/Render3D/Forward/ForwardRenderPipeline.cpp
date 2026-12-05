#include "Render3D/Forward/ForwardRenderPipeline.h"

#include "RHI/Render.h"
#include "RHI/Core/Buffer.h"
#include "Core/Config/ConfigManager.h"
#include "Core/Profiling/Profiling.h"
#include "RHI/Core/RenderingInfoUtils.h"
#include "RHI/Core/Sampler.h"
#include "ECS/Systems/Components/DirectionComponent.h"
#include "Scene3D/TransformComponent.h"
#include "Render3D/Common/PostProcessingStateConfig.h"
#include "Render3D/Shadow/Common/ShadowSettingsConfig.h"
#include "Render3D/Common/FrameRecording.h"
#include "Render3D/Common/ViewPassResources.h"
#include "Render3D/Services/DebugRenderSystem.h"
#include "Render3D/Common/ViewTargetStore.h"
#include "Render3D/Common/ViewGraphName.h"
#include "Render3D/Common/SceneRenderScheduler.h"
#include "Render3D/Pipelines/BloomPostprocessing.h"
#include "Graph/RenderGraph.h"
#include "Render3D/Forward/ForwardFrameGraphOrchestrator.h"
#include "Scene/Core/Scene.h"
#include <glm/gtc/matrix_transform.hpp>
#include <memory>
#include <vector>

namespace ya
{

namespace
{

ForwardDirectionGizmoInput buildForwardDirectionGizmoInput(const TransformComponent& tc)
{
    const glm::mat4 worldTransform = glm::translate(glm::mat4(1.0f), tc.getWorldPosition()) *
                                     glm::mat4_cast(glm::quat(glm::radians(tc.getRotation())));
    const glm::mat4 coneLocalTransf =
        glm::rotate(glm::mat4(1.0f), glm::radians(90.0f), glm::vec3(1, 0, 0)) *
        glm::scale(glm::mat4(1.0f), glm::vec3(0.3f, 1.0f, 0.3f));
    const glm::mat4 cylinderLocalTransf =
        glm::rotate(glm::mat4(1.0f), glm::radians(90.0f), glm::vec3(1, 0, 0)) *
        glm::scale(glm::mat4(1.0f), glm::vec3(0.1f, 1.0f, 0.1f));

    return ForwardDirectionGizmoInput{
        .coneModel     = glm::translate(glm::mat4(1.0f), -tc.getForward()) * coneLocalTransf * worldTransform,
        .cylinderModel = worldTransform * cylinderLocalTransf,
        .lineStart     = tc.getWorldPosition(),
        .lineEnd       = tc.getWorldPosition() + tc.getForward(),
    };
}

RenderAttachmentFormats buildForwardViewFormats(const RenderTargetSpec& spec)
{
    RenderAttachmentFormats formats{};
    formats.colorFormats.reserve(spec.attachments.colorAttach.size());
    for (const auto& desc : spec.attachments.colorAttach) {
        formats.colorFormats.push_back(desc.format);
    }

    if (spec.attachments.depthAttach.has_value()) {
        formats.depthFormat = spec.attachments.depthAttach->format;
    }

    return formats;
}

RenderTargetSpec buildForwardViewRenderTargetSpec(Extent2D extent, EFormat::T colorFormat, EFormat::T depthFormat)
{
    return RenderTargetSpec{
        .label            = "Viewport RenderTarget",
        .renderingMode    = ERenderingMode::DynamicRendering,
        .bSwapChainTarget = false,
        .extent           = extent,
        .frameBufferCount = 1,
        .attachments      = {
            .colorAttach = {
                AttachmentDescription{
                    .index         = 0,
                    .format        = colorFormat,
                    .samples       = ESampleCount::Sample_1,
                    .loadOp        = EAttachmentLoadOp::Clear,
                    .storeOp       = EAttachmentStoreOp::Store,
                    .initialLayout = EImageLayout::ColorAttachmentOptimal,
                    .finalLayout   = EImageLayout::ShaderReadOnlyOptimal,
                    .usage         = EImageUsage::ColorAttachment | EImageUsage::Sampled | EImageUsage::TransferSrc,
                },
            },
            .depthAttach = AttachmentDescription{
                .index          = 1,
                .format         = depthFormat,
                .samples        = ESampleCount::Sample_1,
                .loadOp         = EAttachmentLoadOp::Clear,
                .storeOp        = EAttachmentStoreOp::Store,
                .stencilLoadOp  = EAttachmentLoadOp::Clear,
                .stencilStoreOp = EAttachmentStoreOp::Store,
                .initialLayout  = EImageLayout::DepthStencilAttachmentOptimal,
                .finalLayout    = EImageLayout::DepthStencilAttachmentOptimal,
                .usage          = EImageUsage::DepthStencilAttachment | EImageUsage::Sampled,
            },
        },
    };
}

/// The View's own feature policy. A View that prepared no frame data declares
/// no features, which is a policy of its own rather than "everything".
FRenderFeatureMask viewFeatureMask(const RenderPipelineFrameContext& frame)
{
    return frame.view.frameData ? frame.view.frameData->viewFeatures : 0;
}

void allocateForwardViewPassResources(
    FrameRecording&                        submission,
    IRender*                                 render,
    uint32_t                                 alignment,
    const RenderStageContext&                stageCtx,
    EntityIdPass*                    entityIdPass,
    DebugNormalPass*                 debugNormalPass,
    Sprite2DStage*                   spriteStage,
    ForwardViewAuxPasses&                auxPasses,
    PostProcessingStage*                     postStage,
    ForwardFrameResourceSet::ViewResources&  resources)
{
    const ViewRenderData* frameData = stageCtx.frameData;    if (debugNormalPass && frameData) {
        DebugNormalPass::FrameUBO ubo{};
        ubo.viewProj = frameData->viewProjection;
        writeUniformPassBinding(
            submission,
            render,
            debugNormalPass->getFrameDSL(),
            alignment,
            &ubo,
            sizeof(ubo),
            resources.debugNormals.frame);
    }
    if (entityIdPass && frameData) {
        EntityIdPass::FrameUBO ubo{};
        ubo.viewProj = frameData->viewProjection;
        ubo.view     = frameData->view;
        writeUniformPassBinding(
            submission,
            render,
            entityIdPass->getFrameDSL(),
            alignment,
            &ubo,
            sizeof(ubo),
            resources.entityId.frame);
    }

    if (spriteStage && frameData) {
        const Sprite2DStage::FrameData frame = Sprite2DStage::buildFrameData(stageCtx);
        writeUniformPassBinding(
            submission,
            render,
            spriteStage->getFrameDSL(),
            alignment,
            &frame,
            sizeof(frame),
            resources.sprite.frame);
        spriteStage->updateTextures(submission, *frameData, resources.sprite);
    }

    if (auxPasses.getDebugDSL() && frameData) {
        auto& debugUBO = auxPasses.getDebugUBO();
        debugUBO.projection = frameData->projection;
        debugUBO.view       = frameData->view;
        debugUBO.resolution = glm::ivec2(
            static_cast<int>(stageCtx.viewExtent.width),
            static_cast<int>(stageCtx.viewExtent.height));
        writeUniformPassBinding(
            submission,
            render,
            auxPasses.getDebugDSL(),
            alignment,
            &debugUBO,
            sizeof(debugUBO),
            resources.debug.ubo);
    }

    if (postStage) {
        allocateBloomPassBindings(
            submission,
            postStage->getBloomExtractDSL(),
            postStage->getBloomBlurDSL(),
            postStage->getBloomCompositeDSL(),
            resources.post.bloom);
        resources.post.toneMap.input.set = allocateCombinedImageSamplerSet(
            submission, postStage->getToneMapInputDSL(), 1);
    }
}

} // namespace

void ForwardRenderPipeline::appendRenderTargetEntries(RenderTargetCatalog& catalog) const
{
    catalog.entries.push_back({
        .label            = "Forward View",
        .owner            = RenderTargetCatalog::Entry::EOwner::ForwardView,
        .colorFormats     = _viewFormats.colorFormats,
        .depthFormat      = _viewFormats.depthFormat,
        .extent           = _viewRTSpec.extent,
        .frameBufferCount = 1,
    });
    catalog.entries.push_back({
        .label               = "Forward Shadow",
        .owner               = RenderTargetCatalog::Entry::EOwner::ForwardShadow,
        .depthFormat         = _shadowResources.depthFormat,
        .depthAttachmentView = _shadowResources.directionalResource ? _shadowResources.directionalResource->getImageViewShared() : nullptr,
        .extent              = _shadowResources.directionalExtent,
        .frameBufferCount    = 1,
    });
}

void ForwardRenderPipeline::appendTargetRequests(
    const SceneRenderPlan& plan,
    std::vector<ViewTargetRequest>& out) const
{
    const auto post = resolvePostProcessSettings();
    for (const SceneViewTask& task : plan.viewTasks) {
        if (task.desc.viewId == 0 || !task.output.hasExtent()) {
            continue;
        }
        ViewTargetRequest request{
            .viewId   = task.desc.viewId,
            .pipeline = ERenderPipelineKind::Forward,
            .extent   = task.output.extent,
            .attachments = {
                {EViewAttachment::SceneColor, _viewFormats.colorFormats.front(), _viewRTSpec.attachments.colorAttach.front().usage},
                {EViewAttachment::SceneDepth, _viewFormats.depthFormat.value_or(EFormat::Undefined), _viewRTSpec.attachments.depthAttach->usage, ESampleCount::Sample_1, true},
                {EViewAttachment::DisplayColor, POSTPROCESS_COLOR_FORMAT, EImageUsage::ColorAttachment | EImageUsage::Sampled | EImageUsage::TransferSrc},
                {EViewAttachment::EntityId, EFormat::R32_UINT, EImageUsage::ColorAttachment | EImageUsage::TransferSrc},
            },
        };
        if (isGradingEnabled() && post.bEnableBloom) {
            request.attachments.push_back({EViewAttachment::BloomExtract, BloomPostprocessing::BLOOM_FORMAT, EImageUsage::ColorAttachment | EImageUsage::Sampled});
            request.attachments.push_back({EViewAttachment::BloomBlur, BloomPostprocessing::BLOOM_FORMAT, EImageUsage::ColorAttachment | EImageUsage::Sampled});
            request.attachments.push_back({EViewAttachment::BloomComposite, BloomPostprocessing::BLOOM_FORMAT, EImageUsage::ColorAttachment | EImageUsage::Sampled});
        }
        out.push_back(std::move(request));
    }
}

void ForwardRenderPipeline::rebuildShadowViews()
{
    _shadowResources.rebuildViews(_render, "Shadow Map");

    // One cube array, one descriptor for both forward lit paths: the shader
    // picks the cube with the sample coordinate's w.
    _render->getDescriptorHelper()->updateDescriptorSets({
        IDescriptorSetHelper::writeOneImage(depthBufferShadowDS, 0, _shadowResources.directionalResource ? _shadowResources.directionalResource->getImageView() : nullptr, _shadowResources.sampler.get()),
        WriteDescriptorSet{
            .dstSet          = depthBufferShadowDS,
            .dstBinding      = 1,
            .dstArrayElement = 0,
            .descriptorType  = EPipelineDescriptorType::CombinedImageSampler,
            .descriptorCount = 1,
            .imageInfos      = {DescriptorImageInfo{
                .imageView   = _shadowResources.pointResource && _shadowResources.pointResource->getImageView() ? _shadowResources.pointResource->getImageView()->getHandle() : ImageViewHandle{},
                .sampler     = _shadowResources.sampler ? _shadowResources.sampler->getHandle() : SamplerHandle{},
                .imageLayout = EImageLayout::ShaderReadOnlyOptimal,
            }},
        },
        WriteDescriptorSet{
            .dstSet          = depthBufferShadowDS,
            .dstBinding      = 2,
            .dstArrayElement = 0,
            .descriptorType  = EPipelineDescriptorType::CombinedImageSampler,
            .descriptorCount = 1,
            .imageInfos      = {DescriptorImageInfo{
                .imageView   = _shadowResources.spotResource && _shadowResources.spotResource->getImageView() ? _shadowResources.spotResource->getImageView()->getHandle() : ImageViewHandle{},
                .sampler     = _shadowResources.sampler ? _shadowResources.sampler->getHandle() : SamplerHandle{},
                .imageLayout = EImageLayout::ShaderReadOnlyOptimal,
            }},
        },
    });

    if (_shadowStage && _shadowResources.isValid()) {
        _shadowStage->refreshShadowResources(
            _shadowResources.directionalResource,
            _shadowResources.pointResource,
            _shadowResources.spotResource,
            _shadowResources.depthFormat,
            _shadowResources.directionalExtent,
            _shadowResources.pointExtent,
            _shadowResources.spotExtent);
    }
}

void ForwardRenderPipeline::init(const InitDesc& desc)
{
    _render                 = desc.render;
    _graphExecutor          = _render ? std::make_unique<RenderGraphExecutor>(*_render->getResourceFactory(), "Forward") : nullptr;
    _shadowSettings         = desc.shadowSettings;
    if (_shadowSettings) {
        _frameShadowSettings = *_shadowSettings;
    }
    // The persisted shadow settings are one document shared with the deferred
    // pipeline. Forward used to read only the host's in-memory value, so a
    // project's saved shadow configuration never reached this tier.
    _frameShadowSettings = shadow_settings::loadRuntimeSettings(_frameShadowSettings);
    if (_shadowSettings) {
        *_shadowSettings = _frameShadowSettings;
    }

    initViewResources(desc);
    initPostProcessResources(desc);
    initShadowResources();
    initStageResources();

    // The stages build their pipelines from the one-colour snapshot, but the
    // opaque pass declares a second target (world normal) and Skybox does not.
    // Apply the per-pass formats once here, before the first frame can draw into
    // a pipeline whose attachment count does not match the pass.
    refreshViewStageState();
}

void ForwardRenderPipeline::initViewResources(const InitDesc& desc)
{
    _viewRTSpec = buildForwardViewRenderTargetSpec(
        {.width = static_cast<uint32_t>(desc.viewWidth), .height = static_cast<uint32_t>(desc.viewHeight)},
        VIEWPORT_COLOR_FORMAT,
        DEPTH_FORMAT);
    // The EntityId pass binds the skinning layout the frame resources own, so those resources exist
    // first: one layout for the pass and the materials, declared where the set is owned.
    _frameResources = ya::makeShared<ForwardFrameResourceSet>();
    _frameResources->init(_render);
    _debugRenderSystem = desc.debugRenderSystem;
    _entityIdPass.init(_render, EFormat::R32_UINT, DEPTH_FORMAT, _frameResources->getSkinningDSL());
    refreshViewSnapshot();
}

void ForwardRenderPipeline::initPostProcessResources(const InitDesc& desc)
{
    _postProcessStage.init(PostProcessingStage::InitDesc{
        .render      = _render,
        .colorFormat = POSTPROCESS_COLOR_FORMAT,
        .width       = static_cast<uint32_t>(desc.viewWidth),
        .height      = static_cast<uint32_t>(desc.viewHeight),
    });
    _postProcessStage.getState() = postprocess_settings::loadRuntimeSettings(_postProcessStage.getState());
    // The same one key the Deferred pipeline reads. Forward does have a temporal
    // resolve (ForwardFrameGraphOrchestrator appends the shared TaaStage after
    // the 3D colour is final), so 'taa' is served here, not refused.
    _antiAliasing = aa_settings::loadRuntimeSetting(_antiAliasing);
    applyAntiAliasing(_antiAliasing);
    _deleter.push("PostProcessStage", [this](void*)
                  { _postProcessStage.shutdown(); });
}

void ForwardRenderPipeline::initShadowResources()
{
    const uint32_t shadowResolution = std::max(currentShadowSettings().resolution, 1u);

    _shadowResources.init(_render, ShadowMapResourceDesc{
        .imageLabel      = "Shadow Map Depth",
        .samplerLabel    = "shadow",
        .viewLabelPrefix = "Shadow Map",
        .directionalExtent = {.width = shadowResolution, .height = shadowResolution},
        .pointExtent       = {.width = SHADOW_POINT_RESOLUTION, .height = SHADOW_POINT_RESOLUTION},
        .spotExtent        = {.width = std::min<uint32_t>(shadowResolution, 1024u), .height = std::min<uint32_t>(shadowResolution, 1024u)},
        .depthFormat     = _shadowDepthFormat,
    });

    _descriptorPool = IDescriptorPool::create(_render, DescriptorPoolCreateInfo{
                                                           .label     = "ForwardPipeline Descriptor Pool",
                                                           .maxSets   = 200,
                                                           .poolSizes = {{.type = EPipelineDescriptorType::CombinedImageSampler, .descriptorCount = 600}},
                                                       });
    _deleter.push("OwnedDescriptorPool", [this](void*)
                  { _descriptorPool.reset(); });

    // Set 4 is what PBRForward.slang compiles its shadow samplers into; the lit passes take this
    // layout as their shadow set. Left at the default 0 it collides with the frame UBO set, and GL
    // (which places sets by this field, unlike Vulkan's positional layouts) refused the program.
    depthBufferDSL      = IDescriptorSetLayout::create(_render, DescriptorSetLayoutDesc{
                                                                    .label    = "DepthBuffer_DSL",
                                                                    .bindings = {
                                                                        {.binding = 0, .descriptorType = EPipelineDescriptorType::CombinedImageSampler, .descriptorCount = 1, .stageFlags = EShaderStage::Fragment},
                                                                        {.binding = 1, .descriptorType = EPipelineDescriptorType::CombinedImageSampler, .descriptorCount = 1, .stageFlags = EShaderStage::Fragment},
                                                                        {.binding = 2, .descriptorType = EPipelineDescriptorType::CombinedImageSampler, .descriptorCount = 1, .stageFlags = EShaderStage::Fragment},
                                                                    },
                                                                });
    depthBufferShadowDS = _descriptorPool->allocateDescriptorSets(depthBufferDSL);
    _render->setDebugObjectName(ERenderObject::DescriptorSet, depthBufferShadowDS.ptr, "DepthBuffer_Shadow_DS");
    _deleter.push("DepthBufferDSL", [this](void*)
                  { depthBufferDSL.reset(); });

    _deleter.push("ShadowSampler", [this](void*)
                  { _shadowResources.sampler.reset(); });

    rebuildShadowViews();

    _deleter.push("Shadow ImageViews", [this](void*)
                  { _shadowResources.destroy(); });
}

void ForwardRenderPipeline::initStageResources()
{
    _shadowStage = ya::makeShared<ShadowStage>();
    _shadowStage->init(_render);
    if (_shadowResources.isValid()) {
        _shadowStage->refreshShadowResources(
            _shadowResources.directionalResource,
            _shadowResources.pointResource,
            _shadowResources.spotResource,
            _shadowResources.depthFormat,
            _shadowResources.directionalExtent,
            _shadowResources.pointExtent,
            _shadowResources.spotExtent);
    }

    PipelineRenderingInfo viewportPRI{
        .label                  = "Forward View",
        .colorAttachmentFormats = _viewFormats.colorFormats,
        .depthAttachmentFormat  = _viewFormats.depthFormat.value_or(EFormat::Undefined),
    };
    // The AfterLighting effect. It renders into its own transient image and hands
    // that back as the colour stream, which is what lets forward keep writing the
    // View attachments directly instead of late-lighting into a separate target.
    _ssrStage = ya::makeShared<SSRStage>();
    _ssrStage->init(_render);
    _ssrStage->refreshPipelineFormat(VIEWPORT_COLOR_FORMAT);

    _spriteStage = ya::makeShared<Sprite2DStage>();
    _spriteStage->init(_render);

    // SSR is off by default (it rewrites the View colour), so the persisted
    // runtime settings are what turn it on. Same keys the deferred strategy
    // reads: one editor panel drives both strategies.
    {
        auto& config     = ConfigManager::get();
        _bEnableSSR      = config.getOr<bool>("runtime", "render.deferred.ssrEnabled", _bEnableSSR);
        _ssrMaxDistance  = config.getOr<float>("runtime", "render.deferred.ssr.maxDistance", _ssrMaxDistance);
        _ssrThickness    = config.getOr<float>("runtime", "render.deferred.ssr.thickness", _ssrThickness);
        _ssrIntensity    = config.getOr<float>("runtime", "render.deferred.ssr.intensity", _ssrIntensity);
        _ssrFadeEdge     = config.getOr<float>("runtime", "render.deferred.ssr.fadeEdge", _ssrFadeEdge);
        _ssrStepCount    = config.getOr<float>("runtime", "render.deferred.ssr.stepCount", _ssrStepCount);
        _ssrMinStartOffset     = config.getOr<float>("runtime", "render.deferred.ssr.minStartOffset", _ssrMinStartOffset);
        _ssrAllowOffscreenRays = config.getOr<bool>("runtime", "render.deferred.ssr.allowOffscreenRays", _ssrAllowOffscreenRays);
    }
    _ssrStage->setSettings(_ssrMaxDistance, _ssrThickness, _ssrIntensity, _ssrFadeEdge,
                           static_cast<uint32_t>(std::max(_ssrStepCount, 1.0f)),
                           _ssrMinStartOffset, _ssrAllowOffscreenRays);
    _ssrStage->setEnabled(_bEnableSSR);

    // TAA is a shared stage: this is its second caller, not a second copy. It
    // owns its history images and the ping-pong policy, so all this pipeline has
    // to get right is which colour stream it resolves and that the camera was
    // jittered before anything projected with it.
    _taaStage = ya::makeShared<TaaStage>();
    _taaStage->init(_render);
    _taaStage->refreshPipelineFormat(_viewFormats.colorFormats.empty() ? VIEWPORT_COLOR_FORMAT
                                                                      : _viewFormats.colorFormats.front());
    {
        auto& config          = ConfigManager::get();
        _taaHistoryBlend      = config.getOr<float>("runtime", "render.deferred.taa.historyBlend", _taaHistoryBlend);
        _taaVarianceClipGamma = config.getOr<float>("runtime", "render.deferred.taa.varianceClipGamma", _taaVarianceClipGamma);
    }
    _taaStage->setHistoryBlend(_taaHistoryBlend);
    _taaStage->setVarianceClipGamma(_taaVarianceClipGamma);
    _taaStage->setEnabled(_antiAliasing == EAntiAliasing::TAA);

    _screenSpaceEffects.clear();
    _screenSpaceEffects.add(_ssrStage.get());

    _viewStage = ya::makeShared<ForwardViewStage>();
    _viewStage->initWithDesc(ForwardViewStage::InitDesc{
        .render                             = _render,
        .renderPass                         = nullptr,
        .pipelineRenderingInfo              = viewportPRI,
        .skinningDSL                        = _frameResources ? _frameResources->getSkinningDSL() : nullptr,
        .shadowDSL                          = depthBufferDSL,
        .skyboxFrameDSL                     = _frameResources ? _frameResources->getSkyboxFrameDSL() : nullptr,
        .depthBufferShadowDS                = depthBufferShadowDS,
        .shadowState                        = buildShadowState(),
    });
    // The passes own the lit set-0 layouts; the frame resource set only allocates
    // descriptor sets from them, so it needs them after the passes were created.
    if (_frameResources && _viewStage) {
        _frameResources->setFrameLayouts(_viewStage->getFrameLayouts());
    }

    _deleter.push("Stages", [this](void*)
                  {
        if (_viewStage) { _viewStage->destroy(); _viewStage.reset(); }
        if (_spriteStage) { _spriteStage->destroy(); _spriteStage.reset(); }
        if (_shadowStage) { _shadowStage->destroy(); _shadowStage.reset(); }
        if (_taaStage) { _taaStage->destroy(); _taaStage.reset(); } });
}

void ForwardRenderPipeline::beginSubmission()
{
    applyPendingPostProcessSettings();

    _postProcessStage.beginFrame();
    if (_taaStage) {
        // Submission-scoped warmup, then the mode: a settings change takes effect
        // on the frame it is applied rather than one later.
        _taaStage->beginFrame();
        _taaStage->setEnabled(_antiAliasing == EAntiAliasing::TAA);
    }
}

ViewFamilyRenderResult ForwardRenderPipeline::recordFamily(const ViewFamilyRecordContext& ctx)
{
    YA_PROFILE_FUNCTION();

    ViewFamilyRenderResult result;
    if (ctx.family) {
        result.key = ctx.family->key;
    }
    if (!ctx.cmdBuf || !ctx.submission || !ctx.submission->isRecording()) {
        return result;
    }

    // A family exists because a Scene has content and a View declared it, so an
    // empty family is not a tick to synthesize a View for: there is no View id,
    // no output identity and no declared geometry to record into.
    std::vector<PreparedView> recordings = ctx.views;
    if (recordings.empty()) {
        return result;
    }

    struct ForwardFamilyViewBranch
    {
        RenderPipelineFrameContext frame{};
        RenderStageContext         stageCtx{};
        /// The View's own shadow preparation result, carried from prepare to the
        /// graph build so the shadow stage needs no "current View".
        ShadowPreparedView         shadowPrepared{};
        FrameContext               postContext{};
        std::unique_ptr<ForwardViewStage::PassContext> viewPassContext;
        ForwardFrameResourceSet::Binding frameBinding{};
        ForwardFrameResourceSet::ViewResources* viewResources = nullptr;
        ViewTargetLease targets{};
    };

    RenderGraph graph;
    std::vector<ForwardFamilyViewBranch> liveBranches;
    liveBranches.reserve(recordings.size());
    std::optional<RGPassHandle> familyPredecessor;
    bool preparedSkinning = false;

    for (const PreparedView& recording : recordings) {
        ForwardFamilyViewBranch branch;
        // The View's own declaration and prepared data are the camera: there is
        // no host packet to copy and override field by field.
        const Extent2D viewExtent = recording.task ? recording.task->output.extent : Extent2D{};
        branch.frame = RenderPipelineFrameContext{
            .cmdBuf                  = ctx.cmdBuf,
            .frame                   = ctx.frame,
            .submission              = ctx.submission,
            .view                    = RenderViewRecordingContext{
                .task           = recording.task,
                .frameData      = recording.frameData,
                .viewExtent = viewExtent,
            },
            .derivedScene            = recording.task ? recording.task->desc.scene : nullptr,
            // The View's own debug-export input, resolved by the runtime from the
            // frame's request.
            .bDebugExportsRequested  = recording.bDebugExportsRequested,
        };
        if (shouldSkipView(branch.frame)) {
            continue;
        }
        branch.targets = ctx.targets && recording.task
            ? ctx.targets->lease(recording.task->desc.viewId)
            : ViewTargetLease{};
        if (!branch.targets || !ctx.submission->retain(branch.targets.allocation)) {
            YA_CORE_ERROR("Forward View {} has no prepared target lease",
                          recording.task ? recording.task->desc.viewId : 0);
            continue;
        }

        captureShadowSettings(branch.frame);
        syncFrameSettings(branch.frame);
        applyPendingResourceRefreshes();
        beginViewRecording(branch.frame, branch.targets, branch.stageCtx);
        branch.shadowPrepared = executeShadowPass(branch.frame, branch.stageCtx);

        RenderViewRecordingContext view = branch.frame.view;
        if (view.viewExtent.width == 0 && view.viewExtent.height == 0) {
            view.viewExtent = branch.stageCtx.viewExtent;
        }
        if (_frameResources && !preparedSkinning) {
            if (!_frameResources->prepareSkinning(*branch.frame.submission, view)) {
                YA_CORE_ERROR("Forward viewport skinning resource prepare failed");
            }
            preparedSkinning = true;
        }

        _viewStage->prepare(branch.stageCtx);
        if (_frameResources) {
            const auto* binding = _frameResources->beginView(
                *branch.frame.submission, view, _viewStage->getFramePayloads());
            if (!binding) {
                YA_CORE_ERROR("Forward viewport view binding prepare failed");
                continue;
            }
            branch.frameBinding = *binding;
            branch.viewResources = _frameResources->mutableViewResources(
                branch.frame.submission->flightSlot(), view.viewSlot);
            if (branch.viewResources) {
                const uint32_t alignment = std::max(_render ? _render->getUniformBufferOffsetAlignment() : 1u, 1u);
                allocateForwardViewPassResources(
                    *branch.frame.submission,
                    _render,
                    alignment,
                    branch.stageCtx,
                    &_entityIdPass,
                &_debugNormalPass,
                    _spriteStage.get(),
                    _viewStage->getAuxPasses(),
                    &_postProcessStage,
                    *branch.viewResources);
            }
        }

        branch.postContext = {};
        if (const ViewRenderData* frameData = branch.frame.view.frameData) {
            branch.postContext.view                 = frameData->view;
            branch.postContext.projection           = frameData->projection;
            branch.postContext.viewProjection       = frameData->viewProjection;
            branch.postContext.cameraPos            = frameData->cameraPos;
            branch.postContext.viewOwner            = frameData->viewOwner;
            branch.postContext.extent               = frameData->viewExtent;
        }
        branch.postContext.extent         = branch.stageCtx.viewExtent;

        liveBranches.push_back(std::move(branch));
        ForwardFamilyViewBranch& live = liveBranches.back();
        live.viewPassContext = std::make_unique<ForwardViewStage::PassContext>(
            _viewStage->buildPassContext(live.stageCtx));
        if (live.viewResources) {
            live.viewPassContext->debug = live.viewResources->debug;
        }
        if (!appendViewportPassGraph(
                graph,
                live.frame,
                live.stageCtx,
                live.shadowPrepared,
                live.postContext,
                *live.viewPassContext,
                live.frameBinding,
                live.viewResources,
                live.targets,
                familyPredecessor)) {
            liveBranches.pop_back();
            continue;
        }
        familyPredecessor = graph.lastPassHandle();
    }

    if (liveBranches.empty()) {
        return result;
    }

    YA_CORE_ASSERT(_graphExecutor != nullptr, "ForwardRenderPipeline graph executor is not initialized");
    RGCompiledGraph compiled{};
    RenderGraphExecutionResult execution;
    const bool bExecuted = _graphExecutor->execute(graph, *ctx.cmdBuf, &compiled, &execution);
    if (!bExecuted) {
        return result;
    }
    result.topology = graph.describeCompiledTopology(compiled);

    for (const ForwardFamilyViewBranch& branch : liveBranches) {
        const uint64_t viewId = branch.frame.view.task ? branch.frame.view.task->desc.viewId : 0;
        auto output = collectViewOutput(execution,
                                        branch.frame.view.task,
                                        viewId,
                                        branch.stageCtx.viewExtent,
                                        branch.frame.bDebugExportsRequested);
        output.targets = branch.targets.allocation;
        output.allocationGeneration = branch.targets.allocation ? branch.targets.allocation->generation : 0;
        result.views.push_back(std::move(output));
    }
    return result;
}

bool ForwardRenderPipeline::shouldSkipView(const RenderPipelineFrameContext& frame) const
{
    YA_CORE_ASSERT(frame.cmdBuf, "ForwardRenderPipeline requires command buffer");
    // A View with no extent has no offscreen output to record into.
    return frame.view.viewExtent.width == 0 || frame.view.viewExtent.height == 0;
}

void ForwardRenderPipeline::beginViewRecording(const RenderPipelineFrameContext& frame,
                                               const ViewTargetLease&            targets,
                                               RenderStageContext&               stageCtx)
{
    ViewCameraData camera = frame.view.frameData
                                ? makeViewCameraData(*frame.view.frameData, frame.view.viewExtent)
                                : ViewCameraData{};

    // TAA's sub-pixel offset, and the only place it enters a Forward frame. It
    // lives in the recording camera -- the one every 3D pass projects with --
    // never in the View's declared matrices, so postprocess, overlays and picking
    // keep the projection their owners declared. targets is part of the
    // condition because a View that cannot resolve must not be jittered either.
    const uint32_t viewportWidth    = frame.view.viewExtent.width;
    const uint32_t viewportHeight   = frame.view.viewExtent.height;
    const bool     bResolveTaaFrame = _antiAliasing == EAntiAliasing::TAA && _taaStage && _taaStage->isEnabled() &&
                                      static_cast<bool>(targets) &&
                                      viewportWidth > 0 && viewportHeight > 0;
    if (bResolveTaaFrame) {
        const TaaJitter jitter = makeTaaJitter(frame.frame ? frame.frame->hostTick : 0,
                                               {viewportWidth, viewportHeight});
        camera.projection      = applyTaaJitter(camera.projection, jitter.ndc);
        // Derived, not read: the View's stored product describes the unjittered
        // projection, and every 3D stage has to project through the same shifted
        // matrix the rasterizer used.
        camera.viewProjection  = camera.projection * camera.view;
    }

    stageCtx = RenderStageContext{
        .cmdBuf         = frame.cmdBuf,
        .camera         = camera,
        .geometry       = frame.view.frameData
                              ? ViewGeometryData{.drawBuckets = &frame.view.frameData->drawBuckets}
                              : ViewGeometryData{},
        .frameData      = frame.view.frameData,
        .flightSlot     = frame.frame ? frame.frame->flightSlot : 0,
        .hostTick       = frame.frame ? frame.frame->hostTick : 0,
        .deltaTime      = frame.frame ? frame.frame->deltaTime : 0.0f,
        .timeSeconds    = frame.frame ? frame.frame->elapsedTimeSeconds : 0.0f,
        .viewExtent     = frame.view.viewExtent,
        .derivedScene   = frame.derivedScene,
    };
}

bool ForwardRenderPipeline::setRenderTargetColorFormat(RenderTargetCatalog::Entry::EOwner owner,
                                                       uint32_t                                 attachmentIndex,
                                                       EFormat::T                               format)
{
    bool bFormatChanged = false;
    switch (owner) {
    case RenderTargetCatalog::Entry::EOwner::ForwardView:
        if (attachmentIndex < _viewRTSpec.attachments.colorAttach.size()) {
            auto& colorDesc = _viewRTSpec.attachments.colorAttach[attachmentIndex];
            bFormatChanged  = colorDesc.format != format;
            colorDesc.format = format;
        }
        break;
    default:
        return false;
    }

    if (bFormatChanged) {
        markPendingResourceRefresh(EForwardPendingResourceRefresh::AttachmentFormat);
    }
    return true;
}

bool ForwardRenderPipeline::setRenderTargetDepthFormat(
    RenderTargetCatalog::Entry::EOwner owner,
    EFormat::T format)
{
    if (owner != RenderTargetCatalog::Entry::EOwner::ForwardShadow) {
        return false;
    }
    if (_shadowDepthFormat != format) {
        _shadowDepthFormat = format;
        requestShadowResourceRefresh();
    }
    return true;
}

void ForwardRenderPipeline::markPendingResourceRefresh(EForwardPendingResourceRefresh refresh)
{
    _pendingResourceRefreshMask |= static_cast<uint32_t>(refresh);
}

bool ForwardRenderPipeline::hasPendingResourceRefresh(EForwardPendingResourceRefresh refresh) const
{
    return (_pendingResourceRefreshMask & static_cast<uint32_t>(refresh)) != 0;
}

void ForwardRenderPipeline::clearPendingResourceRefresh(EForwardPendingResourceRefresh refresh)
{
    _pendingResourceRefreshMask &= ~static_cast<uint32_t>(refresh);
}

void ForwardRenderPipeline::requestShadowResourceRefresh()
{
    markPendingResourceRefresh(EForwardPendingResourceRefresh::ShadowResources);
}

void ForwardRenderPipeline::applyPendingResourceRefreshes()
{
    bool bRefreshViewportSnapshot   = false;
    bool bRefreshViewportStageState = false;
    bool bRefreshShadowStageState   = false;

    if (hasPendingResourceRefresh(EForwardPendingResourceRefresh::ShadowResources) && _render) {
        _shadowResources.destroy();
        if (currentShadowSettings().isEnabled()) {
            initShadowResources();
        }
        bRefreshShadowStageState = true;
        clearPendingResourceRefresh(EForwardPendingResourceRefresh::ShadowResources);
    }

    if (hasPendingResourceRefresh(EForwardPendingResourceRefresh::AttachmentFormat)) {
        bRefreshViewportSnapshot   = true;
        bRefreshViewportStageState = true;
        clearPendingResourceRefresh(EForwardPendingResourceRefresh::AttachmentFormat);
    }

    if (bRefreshViewportSnapshot) {
        refreshViewSnapshot();
    }
    if (bRefreshViewportStageState) {
        refreshViewStageState();
    }
    if (bRefreshShadowStageState) {
        refreshShadowStageState();
    }
}

void ForwardRenderPipeline::syncFrameSettings(const RenderPipelineFrameContext& frame)
{
    const ShadowSettings shadowSettings          = currentShadowSettings();
    const uint32_t       desiredShadowResolution = std::max(shadowSettings.resolution, 1u);
    if (shadowSettings.isEnabled()) {
        const bool bShadowResolutionDirty = !_shadowResources.isValid() ||
                                            _shadowResources.directionalExtent.width != desiredShadowResolution ||
                                            _shadowResources.directionalExtent.height != desiredShadowResolution;
        if (bShadowResolutionDirty) {
            requestShadowResourceRefresh();
        }
    }

    syncShadowSettings();
}

void ForwardRenderPipeline::refreshViewSnapshot()
{
    _viewFormats = buildForwardViewFormats(_viewRTSpec);
    const EFormat::T colorFormat =
        _viewFormats.colorFormats.empty() ? VIEWPORT_COLOR_FORMAT : _viewFormats.colorFormats.front();
    const EFormat::T depthFormat = _viewFormats.depthFormat.value_or(DEPTH_FORMAT);
    if (_debugNormalPass.getFrameDSL() == nullptr || colorFormat != _debugNormalColorFormat
        || depthFormat != _debugNormalDepthFormat) {
        _debugNormalPass.destroy();
        _debugNormalPass.init(_render, colorFormat, depthFormat, _frameResources->getSkinningDSL());
        _debugNormalColorFormat = colorFormat;
        _debugNormalDepthFormat = depthFormat;
    }
    if (_taaStage) {
        _taaStage->refreshPipelineFormat(_viewFormats.colorFormats.empty() ? VIEWPORT_COLOR_FORMAT
                                                                          : _viewFormats.colorFormats.front());
    }
}

void ForwardRenderPipeline::refreshViewStageState()
{
    if (_viewStage) {
        _viewStage->refreshPipelineFormats(_viewFormats, VIEWPORT_NORMAL_FORMAT);
    }
    if (_spriteStage && !_viewFormats.colorFormats.empty()) {
        _spriteStage->refreshPipelineFormats(_viewFormats.colorFormats.front(),
                                             _viewFormats.depthFormat.value_or(EFormat::Undefined));
    }
}

void ForwardRenderPipeline::refreshShadowStageState()
{
    if (_viewStage) {
        _viewStage->setDepthBufferShadowDescriptorSet(depthBufferShadowDS);
    }
    if (currentShadowSettings().isEnabled() && _shadowResources.isValid()) {
        rebuildShadowViews();
    }
    syncShadowSettings();
}

void ForwardRenderPipeline::syncShadowSettings()
{
    if (_viewStage) {
        _viewStage->applyShadowState(buildShadowState());
    }
}

void ForwardRenderPipeline::captureShadowSettings(const RenderPipelineFrameContext& frame)
{
    if (frame.frame && frame.frame->shadowSettings) {
        _frameShadowSettings = *frame.frame->shadowSettings;
    }
    else if (_shadowSettings) {
        _frameShadowSettings = *_shadowSettings;
    }
}

ShadowSettings ForwardRenderPipeline::currentShadowSettings() const
{
    return _frameShadowSettings;
}

bool ForwardRenderPipeline::isShadowMappingEnabled() const
{
    return currentShadowSettings().isEnabled();
}

ShadowSettings ForwardRenderPipeline::getCurrentShadowSettings() const
{
    return currentShadowSettings();
}

void ForwardRenderPipeline::requestShadowSettings(const ShadowSettings& shadowSettings)
{
    applyShadowSettings(shadowSettings);
}

PostProcessingState ForwardRenderPipeline::getPostProcessSettings() const
{
    return _postProcessStage.getState();
}

PostProcessingState ForwardRenderPipeline::resolvePostProcessSettings() const
{
    return _pendingPostProcessSettings ? *_pendingPostProcessSettings : _postProcessStage.getState();
}

void ForwardRenderPipeline::requestPostProcessSettings(const PostProcessingState& settings)
{
    _pendingPostProcessSettings = settings;
}

RenderPipelineSettings ForwardRenderPipeline::resolveSettings() const
{
    return {
        .kind                  = ERenderPipelineKind::Forward,
        .shadow                = currentShadowSettings(),
        .postProcessing        = resolvePostProcessSettings(),
        .bSSREnabled           = _ssrStage ? _ssrStage->isEnabled() : _bEnableSSR,
        .ssrMaxDistance        = _ssrStage ? _ssrStage->getMaxDistance() : _ssrMaxDistance,
        .ssrThickness          = _ssrStage ? _ssrStage->getThickness() : _ssrThickness,
        .ssrIntensity          = _ssrStage ? _ssrStage->getIntensity() : _ssrIntensity,
        .ssrFadeEdge           = _ssrStage ? _ssrStage->getFadeEdge() : _ssrFadeEdge,
        .ssrStepCount          = _ssrStage ? static_cast<float>(_ssrStage->getStepCount()) : _ssrStepCount,
        .ssrMinStartOffset     = _ssrStage ? _ssrStage->getMinStartOffset() : _ssrMinStartOffset,
        .ssrAllowOffscreenRays = _ssrStage ? _ssrStage->isAllowOffscreenRays() : _ssrAllowOffscreenRays,
        .antiAliasing          = _antiAliasing,
        .taaHistoryBlend       = _taaStage ? _taaStage->getHistoryBlend() : _taaHistoryBlend,
        .taaVarianceClipGamma  = _taaStage ? _taaStage->getVarianceClipGamma() : _taaVarianceClipGamma,
    };
}

void ForwardRenderPipeline::applyAntiAliasing(EAntiAliasing mode)
{
    _postProcessStage.setAntiAliasing(mode);
    if (_taaStage) {
        _taaStage->setEnabled(mode == EAntiAliasing::TAA);
    }
}

void ForwardRenderPipeline::requestSettings(const RenderPipelineSettings& settings)
{
    _antiAliasing = settings.antiAliasing;
    applyAntiAliasing(_antiAliasing);
    requestShadowSettings(settings.shadow);
    requestPostProcessSettings(settings.postProcessing);

    _bEnableSSR            = settings.bSSREnabled;
    _ssrMaxDistance        = settings.ssrMaxDistance;
    _ssrThickness          = settings.ssrThickness;
    _ssrIntensity          = settings.ssrIntensity;
    _ssrFadeEdge           = settings.ssrFadeEdge;
    _ssrStepCount          = settings.ssrStepCount;
    _ssrMinStartOffset     = settings.ssrMinStartOffset;
    _ssrAllowOffscreenRays = settings.ssrAllowOffscreenRays;
    _taaHistoryBlend        = settings.taaHistoryBlend;
    _taaVarianceClipGamma   = settings.taaVarianceClipGamma;
    if (_taaStage) {
        _taaStage->setHistoryBlend(_taaHistoryBlend);
        _taaStage->setVarianceClipGamma(_taaVarianceClipGamma);
    }
    if (_ssrStage) {
        _ssrStage->setSettings(_ssrMaxDistance, _ssrThickness, _ssrIntensity, _ssrFadeEdge,
                               static_cast<uint32_t>(std::max(_ssrStepCount, 1.0f)),
                               _ssrMinStartOffset, _ssrAllowOffscreenRays);
        _ssrStage->setEnabled(_bEnableSSR);
    }
}

void ForwardRenderPipeline::applyPendingPostProcessSettings()
{
    if (!_pendingPostProcessSettings) {
        return;
    }
    _postProcessStage.getState() = *_pendingPostProcessSettings;
    _pendingPostProcessSettings.reset();
}

void ForwardRenderPipeline::applyShadowSettings(const ShadowSettings& shadowSettings)
{
    const bool bWasEnabled    = currentShadowSettings().isEnabled();
    const bool bWillEnable    = shadowSettings.isEnabled();
    const bool bToggleChanged = bWasEnabled != bWillEnable;

    _frameShadowSettings = shadowSettings;
    if (_shadowSettings) {
        *_shadowSettings = shadowSettings;
    }

    if (bToggleChanged || (shadowSettings.isEnabled() && !_shadowResources.isValid())) {
        requestShadowResourceRefresh();
    }

    syncShadowSettings();
}

ShadowRuntimeState ForwardRenderPipeline::buildShadowState() const
{
    ShadowRuntimeState shadowState{};
    const ShadowSettings shadowSettings = currentShadowSettings();
    shadowState.bEnableShadowMapping    = shadowSettings.isEnabled();
    shadowState.bEnablePointLightShadow = shadowSettings.pointLightEnabled;
    shadowState.maxShadowedPointLights  = shadowSettings.getEffectivePointLightCount();
    shadowState.filter                  = shadowSettings.filter;
    shadowState.bias                    = shadowSettings.bias;
    shadowState.directionalBiasTexels   = shadowSettings.directionalBiasTexels;
    shadowState.normalBiasTexels              = shadowSettings.normalBiasTexels;
    shadowState.shadowMapResolution     = _shadowResources.directionalExtent.width > 0
        ? _shadowResources.directionalExtent.width
        : std::max(shadowSettings.resolution, 1u);

    if (shadowState.bEnableShadowMapping && _shadowResources.directionalResource && _shadowResources.directionalResource->getImageView() && _shadowResources.sampler) {
        shadowState.directionalDepthIV = _shadowResources.directionalResource->getImageView();
        shadowState.sampler            = _shadowResources.sampler.get();
        shadowState.spotDepthIV        = _shadowResources.spotResource ? _shadowResources.spotResource->getImageView() : nullptr;
        shadowState.spotShadowTexelSize = _shadowResources.spotExtent.width > 0
            ? 1.0f / static_cast<float>(_shadowResources.spotExtent.width)
            : 0.0f;
    }

    return shadowState;
}

EFormat::T ForwardRenderPipeline::getViewColorFormat() const
{
    return !_viewFormats.colorFormats.empty() ? _viewFormats.colorFormats.front() : EFormat::Undefined;
}

EFormat::T ForwardRenderPipeline::getViewDepthFormat() const
{
    return _viewFormats.depthFormat.value_or(EFormat::Undefined);
}

ShadowPreparedView ForwardRenderPipeline::executeShadowPass(const RenderPipelineFrameContext& frame,
                                                            RenderStageContext&               stageCtx)
{
    const ShadowSettings shadowSettings = currentShadowSettings();
    if (!shadowSettings.isEnabled() || !_shadowStage) {
        return {};
    }

    _shadowStage->applySettings(shadowSettings);

    if (!frame.submission || !frame.submission->isRecording()) {
        YA_CORE_ERROR("Forward shadow pass requires a recording submission");
        return {};
    }

    RenderViewRecordingContext view = frame.view;
    if (view.viewExtent.width == 0 && view.viewExtent.height == 0) {
        view.viewExtent = stageCtx.viewExtent;
    }
    return _shadowStage->prepareView(*frame.submission, view);
}

void ForwardRenderPipeline::shutdown()
{
    _screenSpaceEffects.clear();
    if (_ssrStage) {
        _ssrStage->destroy();
        _ssrStage.reset();
    }
    if (_taaStage) {
        _taaStage->destroy();
        _taaStage.reset();
    }
    _entityIdPass.destroy();
    _debugNormalPass.destroy();
    _debugRenderSystem = nullptr;
    if (_frameResources) {
        _frameResources->destroy();
        _frameResources.reset();
    }
    _graphExecutor.reset();
    _pendingResourceRefreshMask = 0;
    _viewFormats = {};
    _deleter.clear();
}

bool ForwardRenderPipeline::appendViewportPassGraph(RenderGraph& graph,
                                                    const RenderPipelineFrameContext& frame,
                                                    RenderStageContext&             stageCtx,
                                                    const ShadowPreparedView&       shadowPrepared,
                                                    FrameContext&                    postContext,
                                                    ForwardViewStage::PassContext& viewPassContext,
                                                    const ForwardFrameResourceSet::Binding& frameBinding,
                                                    ForwardFrameResourceSet::ViewResources* viewResources,
                                                    const ViewTargetLease& targets,
                                                    std::optional<RGPassHandle> familyPredecessor)
{
    YA_CORE_ASSERT(_graphExecutor != nullptr, "ForwardRenderPipeline graph executor is not initialized");

    std::vector<ForwardDirectionGizmoInput> directionGizmos;
    if (auto* activeScene = frame.derivedScene) {
        const auto& dirView = activeScene->getRegistry().view<TransformComponent, DirectionComponent>();
        for (auto entity : dirView) {
            const auto& [tc, direction] = dirView.get(entity);
            (void)direction;
            directionGizmos.push_back(buildForwardDirectionGizmoInput(tc));
        }
    }

    RenderTargetSpec viewRTSpec = _viewRTSpec;
    if (stageCtx.viewExtent.width > 0 && stageCtx.viewExtent.height > 0) {
        viewRTSpec.extent = stageCtx.viewExtent;
    }
    _frameGraphOrchestrator.build(
        ForwardFrameGraphOrchestrator::BuildDependencies{
            .viewStage          = _viewStage.get(),
            .spriteStage        = _spriteStage.get(),
            .entityIdPass       = &_entityIdPass,            .debugNormalPass    = &_debugNormalPass,
            .debugNormalSettings =
                _debugRenderSystem ? _debugRenderSystem->buildNormalSettings() : DebugNormalSettings{},
            .shadowStage        = _shadowStage.get(),
            .postProcessStage   = &_postProcessStage,
            .screenSpaceEffects = &_screenSpaceEffects,
            .taaStage           = _taaStage.get(),
        },
        ForwardFrameGraphOrchestrator::BuildInputs{
            .graph                    = &graph,
            .stageCtx                 = &stageCtx,
            .frameBinding             = frameBinding,
            .viewRTSpec           = &viewRTSpec,
            .directionGizmos          = std::move(directionGizmos),
            .viewPassContext      = &viewPassContext,
            .postContext              = &postContext,
            .bEnableShadow            = _shadowStage && currentShadowSettings().isEnabled(),
            .bExportDebugTargets      = frame.bDebugExportsRequested,
            .shadowPrepared           = shadowPrepared,
            .bPostprocessOutputIsSRGB = EFormat::isSRGB(POSTPROCESS_COLOR_FORMAT),
            .viewId                   = frame.view.task ? frame.view.task->desc.viewId : 0,
            .viewResources            = viewResources,
            .targets                  = &targets,
            .familyPredecessor        = familyPredecessor,
            .submission               = frame.submission,
        });
    return true;
}

RenderViewOutput ForwardRenderPipeline::collectViewOutput(const RenderGraphExecutionResult& result,
                                                          const SceneViewTask* task,
                                                          uint64_t viewId,
                                                          Extent2D viewExtent,
                                                          bool bExportDebugTargets) const
{
    RenderViewOutput output;
    if (task) {
        output.desc = task->output;
    }
    output.desc.viewId = viewId != 0 ? viewId : (task ? task->desc.viewId : 0);
    if (!output.desc.hasExtent()) {
        output.desc.extent = viewExtent;
    }
    output.color    = result.getExportedTextureShared(makeViewGraphName(forward_graph_exports::viewColor, viewId));
    output.depth    = result.getExportedTextureShared(makeViewGraphName(forward_graph_exports::viewDepth, viewId));
    output.entityId = result.getExportedTextureShared(makeViewGraphName(forward_graph_exports::entityId, viewId));
    // Inspector-only outputs: with this View not exporting, the graph published
    // neither the normals nor the bloom chain, so there is nothing to look up.
    if (bExportDebugTargets) {
        output.viewNormals = result.getExportedTextureShared(
            makeViewGraphName(forward_graph_exports::viewNormals, viewId));
        output.bloomExtract = result.getExportedTextureShared(makeViewGraphName(BloomPostprocessing::kExtractExportName, viewId));
        output.bloomBlur    = result.getExportedTextureShared(makeViewGraphName(BloomPostprocessing::kBlurPongExportName, viewId));
        if (!output.bloomBlur) {
            output.bloomBlur = result.getExportedTextureShared(makeViewGraphName(BloomPostprocessing::kBlurPingExportName, viewId));
        }
        output.bloomComposite = result.getExportedTextureShared(makeViewGraphName(BloomPostprocessing::kOutputExportName, viewId));
    }
    const auto postprocess = result.getExportedTextureShared(makeViewGraphName(PostProcessingStage::kOutputExportName, viewId));
    // The display image is the finalize output, always: finalize is the pass
    // that encodes the renderer's linear color, so it runs every frame and the
    // display image never falls back to the raw color attachment. A fallback
    // here is what let a presentation pass rescue an unencoded image by grading
    // it itself, which double-graded the normal path.
    output.display = postprocess;
    if (output.color) {
        output.desc.colorFormat = output.color->getFormat();
        if (!output.desc.hasExtent()) {
            output.desc.extent = output.color->getExtent();
        }
    }
    if (output.depth) {
        output.desc.depthFormat = output.depth->getFormat();
    }
    return output;
}

const ShadowMapResources* ForwardRenderPipeline::getShadowMapResources() const
{
    return &_shadowResources;
}

} // namespace ya
