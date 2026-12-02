#include "Render3D/Deferred/DeferredRenderPipeline.h"

#include "Core/Profiling/PerfKeys.h"
#include "Core/Profiling/PerfState.h"
#include "Core/Profiling/Profiling.h"
#include "Render3D/Deferred/DeferredAttachmentFormats.h"
#include "Render3D/Deferred/DeferredFrameGraphPasses.h"
#include "ECS/Component/2D/BillboardComponent.h"
#include "ECS/Component/3D/SkyboxComponent.h"
#include "ECS/Systems/Components/DirectionComponent.h"
#include "ECS/Component/Mesh/MeshRendererComponent.h"
#include "Scene3D/TransformComponent.h"
#include "Render/Resources/TextureSlotBinding.h"
#include "Render3D/Common/RenderRecordingContext.h"
#include "Render3D/Common/FrameRecording.h"
#include "Render3D/Common/ViewPassResources.h"
#include "Render3D/Common/ViewTargetStore.h"
#include "Render3D/Common/ViewGraphName.h"
#include "Render3D/Common/SceneRenderScheduler.h"
#include "Render3D/Pipelines/BloomPostprocessing.h"
#include "Render3D/EnvironmentLighting/EnvironmentLightingProcessor.h"
#include "RHI/Core/Sampler.h"
#include "Graph/RenderGraphImportUtils.h"
#include "RHI/Core/ImageResource.h"
#include "RHI/Core/Swapchain.h"
#include "RHI/Core/Texture.h"
#include "Resource/Mesh/PrimitiveMeshCache.h"

#include "Render3D/Common/PostProcessingStateConfig.h"
#include "Render3D/Common/FogSettingsConfig.h"
#include "Render3D/Shadow/Common/ShadowSettingsConfig.h"
#include "Graph/RenderGraphExecutor.h"
#include "Graph/RenderGraph.h"
#include "Core/Config/ConfigManager.h"
#include "Scene/Core/Scene.h"
#include <algorithm>
#include <chrono>
#include <format>
#include <limits>
#include <vector>

namespace ya
{

namespace
{

EFormat::T chooseSupportedAttachmentFormat(IRender* render,
                                           std::string_view label,
                                           EImageUsage::T usage,
                                           std::initializer_list<EFormat::T> candidates,
                                           EImageCreateFlag::T flags = EImageCreateFlag::None,
                                           ESampleCount::T samples = ESampleCount::Sample_1)
{
    YA_CORE_ASSERT(render, "chooseSupportedAttachmentFormat requires render backend");
    for (const auto format : candidates) {
        if (render->isImageFormatSupported(format, usage, flags, samples)) {
            return format;
        }
    }

    const auto preferred = candidates.begin();
    YA_CORE_WARN("No supported attachment format found for '{}', keeping preferred format {}", label, preferred != candidates.end() ? std::to_string(*preferred) : "Undefined");
    return preferred != candidates.end() ? *preferred : EFormat::Undefined;
}

ViewOverlayStage::FrameInputs::DirectionGizmoInput buildDirectionGizmoInput(const TransformComponent& tc)
{
    const glm::mat4 worldTransform = glm::translate(glm::mat4(1.0f), tc.getWorldPosition()) *
                                     glm::mat4_cast(glm::quat(glm::radians(tc.getRotation())));
    const glm::mat4 coneLocalTransf =
        glm::rotate(glm::mat4(1.0f), glm::radians(90.0f), glm::vec3(1, 0, 0)) *
        glm::scale(glm::mat4(1.0f), glm::vec3(0.3f, 1.0f, 0.3f));
    const glm::mat4 cylinderLocalTransf =
        glm::rotate(glm::mat4(1.0f), glm::radians(90.0f), glm::vec3(1, 0, 0)) *
        glm::scale(glm::mat4(1.0f), glm::vec3(0.1f, 1.0f, 0.1f));

    return ViewOverlayStage::FrameInputs::DirectionGizmoInput{
        .coneModel     = glm::translate(glm::mat4(1.0f), -tc.getForward()) * coneLocalTransf * worldTransform,
        .cylinderModel = worldTransform * cylinderLocalTransf,
        .lineStart     = tc.getWorldPosition(),
        .lineEnd       = tc.getWorldPosition() + tc.getForward(),
    };
}

RenderTargetSpec buildDeferredGBufferRenderTargetSpec(Extent2D extent,
                                                            EFormat::T signedLinearFormat,
                                                            EFormat::T linearFormat,
                                                            EFormat::T shadingModelFormat,
                                                            EFormat::T depthFormat);
RenderTargetSpec buildDeferredViewRenderTargetSpec(Extent2D extent, EFormat::T colorFormat);
DeferredAttachmentFormats buildDeferredFormatsFromSpec(const RenderTargetSpec& spec);

RenderTargetSpec buildDeferredGBufferRenderTargetSpec(Extent2D extent,
                                                            EFormat::T signedLinearFormat,
                                                            EFormat::T linearFormat,
                                                            EFormat::T shadingModelFormat,
                                                            EFormat::T depthFormat)
{
    return RenderTargetSpec{
        .label            = "GBuffer RenderTarget",
        .renderingMode    = ERenderingMode::DynamicRendering,
        .bSwapChainTarget = false,
        .extent           = extent,
        .frameBufferCount = 1,
        .attachments      = {
            .colorAttach = {
                AttachmentDescription{
                    .index         = 0,
                    .format        = signedLinearFormat,
                    .initialLayout = EImageLayout::ColorAttachmentOptimal,
                    .finalLayout   = EImageLayout::ShaderReadOnlyOptimal,
                    .usage         = EImageUsage::ColorAttachment | EImageUsage::Sampled,
                },
                AttachmentDescription{
                    .index         = 1,
                    .format        = signedLinearFormat,
                    .initialLayout = EImageLayout::ColorAttachmentOptimal,
                    .finalLayout   = EImageLayout::ShaderReadOnlyOptimal,
                    .usage         = EImageUsage::ColorAttachment | EImageUsage::Sampled,
                },
                AttachmentDescription{
                    .index         = 2,
                    .format        = linearFormat,
                    .initialLayout = EImageLayout::ColorAttachmentOptimal,
                    .finalLayout   = EImageLayout::ShaderReadOnlyOptimal,
                    .usage         = EImageUsage::ColorAttachment | EImageUsage::Sampled,
                },
                AttachmentDescription{
                    .index         = 3,
                    .format        = shadingModelFormat,
                    .initialLayout = EImageLayout::ColorAttachmentOptimal,
                    .finalLayout   = EImageLayout::ShaderReadOnlyOptimal,
                    .usage         = EImageUsage::ColorAttachment | EImageUsage::Sampled,
                },
            },
            .depthAttach = AttachmentDescription{
                .index          = 4,
                .format         = depthFormat,
                .loadOp         = EAttachmentLoadOp::Clear,
                .storeOp        = EAttachmentStoreOp::Store,
                .stencilLoadOp  = EAttachmentLoadOp::Clear,
                .stencilStoreOp = EAttachmentStoreOp::Store,
                .initialLayout  = EImageLayout::DepthStencilAttachmentOptimal,
                .finalLayout    = EImageLayout::ShaderReadOnlyOptimal,
                .usage          = EImageUsage::DepthStencilAttachment | EImageUsage::Sampled,
            },
        },
    };
}

RenderTargetSpec buildDeferredViewRenderTargetSpec(Extent2D extent, EFormat::T colorFormat)
{
    return RenderTargetSpec{
        .label            = "Deferred View RT",
        .bSwapChainTarget = false,
        .extent           = extent,
        .attachments      = {
            .colorAttach = {
                AttachmentDescription{
                    .index          = 0,
                    .format         = colorFormat,
                    .samples        = ESampleCount::Sample_1,
                    .loadOp         = EAttachmentLoadOp::Clear,
                    .storeOp        = EAttachmentStoreOp::Store,
                    .stencilLoadOp  = EAttachmentLoadOp::DontCare,
                    .stencilStoreOp = EAttachmentStoreOp::DontCare,
                    .initialLayout  = EImageLayout::ColorAttachmentOptimal,
                    .finalLayout    = EImageLayout::ShaderReadOnlyOptimal,
                    .usage          = EImageUsage::ColorAttachment | EImageUsage::Sampled | EImageUsage::TransferSrc,
                },
            },
        },
    };
}

DeferredAttachmentFormats buildDeferredFormatsFromSpec(const RenderTargetSpec& spec)
{
    DeferredAttachmentFormats formats{};
    formats.colorFormats.reserve(spec.attachments.colorAttach.size());
    for (const auto& colorDesc : spec.attachments.colorAttach) {
        formats.colorFormats.push_back(colorDesc.format);
    }
    if (spec.attachments.depthAttach.has_value()) {
        formats.depthFormat = spec.attachments.depthAttach->format;
    }
    return formats;
}

void allocateDeferredViewPassResources(
    FrameRecording&                         submission,
    IRender*                                  render,
    uint32_t                                  alignment,
    const ViewRenderData*                    frameData,
    SSAOStage*                                ssaoStage,
    LightStage*                               lightStage,
    EntityIdPass*                     entityIdPass,
    DebugNormalPass*                  debugNormalPass,
    ViewOverlayStage*                     overlayStage,
    Sprite2DStage*                        spriteStage,
    PostProcessingStage*                      postStage,
    ViewOverlayStage::FrameInputs*        overlayInputs,
    DeferredFrameResourceSet::ViewResources&  resources)
{
    if (ssaoStage) {
        resources.ssao.inputs.set = allocateCombinedImageSamplerSet(submission, ssaoStage->getInputDSL(), 4);
    }
    if (lightStage) {
        resources.lighting.gBufferTextures.set = allocateCombinedImageSamplerSet(
            submission, lightStage->getGBufferTextureDSL(), 5);
        resources.lighting.shadows.set = allocateCombinedImageSamplerSet(
            submission,
            lightStage->getShadowDSL(),
            1u + static_cast<uint32_t>(MAX_POINT_LIGHTS));
        lightStage->writeShadowDescriptors(resources.lighting.shadows.set);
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
    if (debugNormalPass && frameData) {
        DebugNormalPass::FrameUBO ubo{};
        ubo.viewProj = frameData->viewProjection;
        writeUniformPassBinding(submission,
                                render,
                                debugNormalPass->getFrameDSL(),
                                alignment,
                                &ubo,
                                sizeof(ubo),
                                resources.debugNormals.frame);
    }
    if (overlayStage && frameData) {
        ViewOverlayStage::BillboardFrameUBO ubo{
            .viewProjection = frameData->viewProjection,
            .view           = frameData->view,
        };
        writeUniformPassBinding(
            submission,
            render,
            overlayStage->getBillboardFrameDSL(),
            alignment,
            &ubo,
            sizeof(ubo),
            resources.overlay.billboardFrame);
        resources.overlay.billboardTextures.set = allocateCombinedImageSamplerSet(
            submission,
            overlayStage->getBillboardTextureDSL(),
            ViewOverlayStage::kBillboardTextureCount);
        if (overlayInputs) {
            overlayStage->updateBillboardTextures(*overlayInputs, resources.overlay);
        }
    }
    if (spriteStage && frameData) {
        const Sprite2DStage::FrameData frame = Sprite2DStage::FrameData{
            .viewProj = frameData->viewProjection,
        };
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

DeferredRenderPipeline::~DeferredRenderPipeline()
{
    shutdown();
}

void DeferredRenderPipeline::initShadowResources()
{
    if (!_render || _resourceContext.shadowMaps().isValid()) {
        return;
    }

    const auto  shadowSettings      = currentShadowSettings();
    const uint32_t shadowResolution = std::max(shadowSettings.resolution, 1u);

    _resourceContext.shadowMaps().init(_render, ShadowMapResourceDesc{
        .imageLabel        = "Deferred Shadow Depth",
        .samplerLabel      = "deferred-shadow",
        .viewLabelPrefix   = "Deferred Shadow",
        .directionalExtent = {.width = shadowResolution, .height = shadowResolution},
        .spotExtent        = {.width = std::min<uint32_t>(shadowResolution, 1024u), .height = std::min<uint32_t>(shadowResolution, 1024u)},
        .pointExtent       = {.width = SHADOW_POINT_RESOLUTION, .height = SHADOW_POINT_RESOLUTION},
        .depthFormat       = _shadowDepthFormat,
    });
}

void DeferredRenderPipeline::resolveRuntimeFormats()
{
    constexpr auto sampledColorUsage = static_cast<EImageUsage::T>(EImageUsage::ColorAttachment | EImageUsage::Sampled);
    constexpr auto sampledDepthUsage = static_cast<EImageUsage::T>(EImageUsage::DepthStencilAttachment | EImageUsage::Sampled);

    _gBufferSignedLinearFormat = chooseSupportedAttachmentFormat(
        _render,
        "Deferred GBuffer HDR",
        sampledColorUsage,
        {SIGNED_LINEAR_FORMAT, EFormat::R8G8B8A8_UNORM});
    _viewColorFormat = chooseSupportedAttachmentFormat(
        _render,
        "Deferred View Color",
        static_cast<EImageUsage::T>(sampledColorUsage | EImageUsage::TransferSrc),
        {VIEWPORT_COLOR_FORMAT, EFormat::R8G8B8A8_UNORM});
    _sharedDepthFormat = chooseSupportedAttachmentFormat(
        _render,
        "Deferred Shared Depth",
        sampledDepthUsage,
        {DEPTH_FORMAT, EFormat::D32_SFLOAT_S8_UINT, EFormat::D24_UNORM_S8_UINT, EFormat::D16_UNORM});
    _shadowDepthFormat = chooseSupportedAttachmentFormat(
        _render,
        "Deferred Shadow Depth",
        sampledDepthUsage,
        {SHADOW_DEPTH_FORMAT, EFormat::D32_SFLOAT_S8_UINT, EFormat::D24_UNORM_S8_UINT, EFormat::D16_UNORM},
        EImageCreateFlag::CubeCompatible);
}

void DeferredRenderPipeline::initRenderTargetSpecs(Extent2D extent)
{
    _gBufferRTSpec = buildDeferredGBufferRenderTargetSpec(
        extent,
        _gBufferSignedLinearFormat,
        LINEAR_FORMAT,
        SHADING_MODEL_FORMAT,
        _sharedDepthFormat);
    _viewRTSpec = buildDeferredViewRenderTargetSpec(extent, _viewColorFormat);
}

void DeferredRenderPipeline::destroyShadowResources()
{
    if (_shadowStage) {
        _shadowStage->destroy();
        _shadowStage.reset();
    }

    _resourceContext.shadowMaps().destroy();
}

void DeferredRenderPipeline::syncShadowSettings()
{
    const auto shadowState = buildShadowState();

    if (_lightStage) {
        _lightStage->applyShadowState(shadowState);
    }

    if (_resourceContext.frameResources()) {
        _resourceContext.frameResources()->applyShadowState(shadowState);
    }
    if (_bLitPassesReady) {
        _litPasses.applyShadowState(shadowState);
    }
}

ShadowSettings DeferredRenderPipeline::currentShadowSettings() const
{
    return _frameShadowSettings;
}

RenderPipelineSettings DeferredRenderPipeline::buildSettingsSnapshot() const
{
    return {
        .kind              = ERenderPipelineKind::Deferred,
        .shadow            = currentShadowSettings(),
        .postProcessing    = _postProcessStage.getState(),
        // Publish what the stage is running, not what was requested last.
        .fog               = _fogStage ? _fogStage->getSettings() : _fog,
        .bShowWorldGrid    = _bShowWorldGrid,
        .bSSAOEnabled      = _bEnableSSAO,
        .antiAliasing      = _antiAliasing,
        .taaHistoryBlend   = _taaStage ? _taaStage->getHistoryBlend() : _taaHistoryBlend,
        .taaVarianceClipGamma = _taaStage ? _taaStage->getVarianceClipGamma() : _taaVarianceClipGamma,
        .bSSAOBlurEnabled  = _ssaoStage ? _ssaoStage->isBlurEnabled() : _bSSAOBlurEnabled,
        .bSSREnabled       = isSSREnabled(),
        .ssrMaxDistance       = _ssrStage ? _ssrStage->getMaxDistance() : _ssrMaxDistance,
        .ssrThickness         = _ssrStage ? _ssrStage->getThickness() : _ssrThickness,
        .ssrIntensity         = _ssrStage ? _ssrStage->getIntensity() : _ssrIntensity,
        .ssrFadeEdge          = _ssrStage ? _ssrStage->getFadeEdge() : _ssrFadeEdge,
        .ssrStepCount         = _ssrStage ? static_cast<float>(_ssrStage->getStepCount()) : _ssrStepCount,
        .ssrMinStartOffset    = _ssrStage ? _ssrStage->getMinStartOffset() : _ssrMinStartOffset,
        .ssrAllowOffscreenRays = _ssrStage ? _ssrStage->isAllowOffscreenRays() : _ssrAllowOffscreenRays,
        .ssaoRadius        = _ssaoStage ? _ssaoStage->getRadius() : _ssaoRadius,
        .ssaoBias          = _ssaoStage ? _ssaoStage->getBias() : _ssaoBias,
        .ssaoPower         = _ssaoStage ? _ssaoStage->getPower() : _ssaoPower,
        .ssaoIntensity     = _ssaoStage ? _ssaoStage->getIntensity() : _ssaoIntensity,
        .bPBRDiffuseIBL    = _lightStage ? _lightStage->isPBRDiffuseIBLEnabled() : _bEnablePBRDiffuseIBL,
        .bPBRSpecularIBL   = _lightStage ? _lightStage->isPBRSpecularIBLEnabled() : _bEnablePBRSpecularIBL,
    };
}

RenderPipelineSettings DeferredRenderPipeline::resolveSettings() const
{
    return _pendingSettings ? *_pendingSettings : buildSettingsSnapshot();
}

void DeferredRenderPipeline::requestSettings(const RenderPipelineSettings& settings)
{
    _pendingSettings = settings;
}

void DeferredRenderPipeline::setSSREnabled(bool enabled)
{
    _bEnableSSR = enabled;
    if (_ssrStage) {
        _ssrStage->setEnabled(enabled);
    }
}

bool DeferredRenderPipeline::isSSREnabled() const
{
    return _ssrStage ? _ssrStage->isEnabled() : _bEnableSSR;
}

bool DeferredRenderPipeline::isShadowMappingEnabled() const
{
    return currentShadowSettings().isEnabled();
}

const ShadowMapResources* DeferredRenderPipeline::getShadowMapResources() const
{
    return &_resourceContext.shadowMaps();
}

ShadowRuntimeState DeferredRenderPipeline::buildShadowState() const
{
    ShadowRuntimeState shadowState{};
    const ShadowSettings shadowSettings = currentShadowSettings();
    shadowState.bEnableShadowMapping    = shadowSettings.isEnabled();
    shadowState.bEnablePointLightShadow = shadowSettings.pointLightEnabled;
    shadowState.maxShadowedPointLights  = shadowSettings.getEffectivePointLightCount();
    shadowState.shadowMapResolution     = _resourceContext.shadowMaps().directionalExtent.width > 0 ? _resourceContext.shadowMaps().directionalExtent.width : std::max(shadowSettings.resolution, 1u);
    shadowState.filter                  = shadowSettings.filter;
    shadowState.bias                    = shadowSettings.bias;
    shadowState.normalBiasTexels              = shadowSettings.normalBiasTexels;

    const ShadowMapResources& shadowMaps = _resourceContext.shadowMaps();
    if (shadowState.bEnableShadowMapping && shadowMaps.directionalResource && shadowMaps.directionalResource->getImageView() && shadowMaps.sampler) {
        shadowState.directionalDepthIV = shadowMaps.directionalResource->getImageView();
        shadowState.sampler            = shadowMaps.sampler.get();
        shadowState.pointCubeArrayIV   = shadowMaps.pointResource ? shadowMaps.pointResource->getImageView() : nullptr;
        shadowState.spotDepthIV        = shadowMaps.spotResource ? shadowMaps.spotResource->getImageView() : nullptr;
        shadowState.spotShadowTexelSize = _resourceContext.shadowMaps().spotExtent.width > 0
            ? 1.0f / static_cast<float>(_resourceContext.shadowMaps().spotExtent.width)
            : 0.0f;
    }

    return shadowState;
}

void DeferredRenderPipeline::applyAntiAliasing()
{
    // The mode is the one truth: TAA's stage and FXAA's pass are both derived
    // from it, so they cannot both be on and cannot be off by accident.
    if (_taaStage) {
        _taaStage->setEnabled(_antiAliasing == EAntiAliasing::TAA);
        _taaStage->setHistoryBlend(_taaHistoryBlend);
        _taaStage->setVarianceClipGamma(_taaVarianceClipGamma);
    }
    _postProcessStage.setAntiAliasing(_antiAliasing);
}

void DeferredRenderPipeline::applyPendingSettings()
{
    if (!_pendingSettings) {
        return;
    }

    const RenderPipelineSettings settings = std::move(*_pendingSettings);
    _pendingSettings.reset();

    _bShowWorldGrid = settings.bShowWorldGrid;
    if (_overlayStage) {
        _overlayStage->setShowWorldGrid(_bShowWorldGrid);
    }
    setSSAOEnabled(settings.bSSAOEnabled);
    _antiAliasing         = settings.antiAliasing;
    _taaHistoryBlend      = settings.taaHistoryBlend;
    _taaVarianceClipGamma = settings.taaVarianceClipGamma;
    setSSREnabled(settings.bSSREnabled);
    _ssrMaxDistance        = settings.ssrMaxDistance;
    _ssrThickness          = settings.ssrThickness;
    _ssrIntensity          = settings.ssrIntensity;
    _ssrFadeEdge           = settings.ssrFadeEdge;
    _ssrStepCount          = settings.ssrStepCount;
    _ssrMinStartOffset     = settings.ssrMinStartOffset;
    _ssrAllowOffscreenRays = settings.ssrAllowOffscreenRays;
    _ssaoRadius            = settings.ssaoRadius;
    _ssaoBias              = settings.ssaoBias;
    _ssaoPower             = settings.ssaoPower;
    _ssaoIntensity         = settings.ssaoIntensity;
    _bSSAOBlurEnabled      = settings.bSSAOBlurEnabled;
    _bEnablePBRDiffuseIBL  = settings.bPBRDiffuseIBL;
    _bEnablePBRSpecularIBL = settings.bPBRSpecularIBL;
    _postProcessStage.getState() = settings.postProcessing;
    // Fog is one struct end to end: the settings copy is what the stage runs.
    _fog = settings.fog;
    applyShadowSettings(settings.shadow);
    if (_ssaoStage) {
        _ssaoStage->setSettings(_ssaoRadius, _ssaoBias, _ssaoPower, _ssaoIntensity);
        _ssaoStage->setBlurEnabled(_bSSAOBlurEnabled);
    }
    if (_fogStage) {
        _fogStage->setSettings(_fog);
    }
    applyAntiAliasing();
    if (_ssrStage) {
        _ssrStage->setSettings(_ssrMaxDistance, _ssrThickness, _ssrIntensity, _ssrFadeEdge,
                               static_cast<uint32_t>(std::max(_ssrStepCount, 1.0f)),
                               _ssrMinStartOffset, _ssrAllowOffscreenRays);
    }
    if (_lightStage) {
        _lightStage->setIBLSettings(_bEnablePBRDiffuseIBL, _bEnablePBRSpecularIBL);
    }
}

void DeferredRenderPipeline::applyShadowSettings(const ShadowSettings& shadowSettings)
{
    const bool bWasEnabled    = currentShadowSettings().isEnabled();
    const bool bWillEnable    = shadowSettings.isEnabled();
    const bool bToggleChanged = bWasEnabled != bWillEnable;

    _frameShadowSettings = shadowSettings;
    if (_shadowSettings) {
        *_shadowSettings = shadowSettings;
    }

    if (bToggleChanged || (shadowSettings.isEnabled() && !_resourceContext.shadowMaps().isValid())) {
        requestShadowResourceRefresh();
    }

    syncShadowSettings();
}

void DeferredRenderPipeline::loadPersistentSettings()
{
    constexpr const char* RUNTIME_CONFIG_DOCUMENT = "runtime";

    auto& config = ConfigManager::get();
    // The colour-stream row order is the backend convention, stated once in
    // RenderCapabilities::viewport. There is no config key for it: a pass asks
    // which kind it is, not what value to use.
    _bShowWorldGrid    = config.getOr<bool>(RUNTIME_CONFIG_DOCUMENT, "render.deferred.worldGrid", _bShowWorldGrid);
    _bEnableSSAO       = config.getOr<bool>(RUNTIME_CONFIG_DOCUMENT, "render.deferred.ssaoEnabled", _bEnableSSAO);
    _bEnableSSR        = config.getOr<bool>(RUNTIME_CONFIG_DOCUMENT, "render.deferred.ssrEnabled", _bEnableSSR);
    // One key for the mode; the legacy fxaa/taa switches are mapped only when it
    // is absent (see aa_settings).
    _antiAliasing         = aa_settings::loadRuntimeSetting(_antiAliasing);
    // The config load has to reach the stages too: reading the mode into a member
    // and leaving the stages on their defaults is what made FXAA a no-op at
    // startup even when the mode said otherwise.
    applyAntiAliasing();
    _taaHistoryBlend      = config.getOr<float>(RUNTIME_CONFIG_DOCUMENT, "render.deferred.taa.historyBlend", _taaHistoryBlend);
    _taaVarianceClipGamma = config.getOr<float>(RUNTIME_CONFIG_DOCUMENT, "render.deferred.taa.varianceClipGamma", _taaVarianceClipGamma);
    _ssrMaxDistance       = config.getOr<float>(RUNTIME_CONFIG_DOCUMENT, "render.deferred.ssr.maxDistance", _ssrMaxDistance);
    _ssrThickness         = config.getOr<float>(RUNTIME_CONFIG_DOCUMENT, "render.deferred.ssr.thickness", _ssrThickness);
    _ssrIntensity         = config.getOr<float>(RUNTIME_CONFIG_DOCUMENT, "render.deferred.ssr.intensity", _ssrIntensity);
    _ssrFadeEdge          = config.getOr<float>(RUNTIME_CONFIG_DOCUMENT, "render.deferred.ssr.fadeEdge", _ssrFadeEdge);
    _ssrStepCount         = config.getOr<float>(RUNTIME_CONFIG_DOCUMENT, "render.deferred.ssr.stepCount", _ssrStepCount);
    _ssrMinStartOffset    = config.getOr<float>(RUNTIME_CONFIG_DOCUMENT, "render.deferred.ssr.minStartOffset", _ssrMinStartOffset);
    _ssrAllowOffscreenRays = config.getOr<bool>(RUNTIME_CONFIG_DOCUMENT, "render.deferred.ssr.allowOffscreenRays", _ssrAllowOffscreenRays);
    _ssaoRadius        = config.getOr<float>(RUNTIME_CONFIG_DOCUMENT, "render.deferred.ssao.radius", _ssaoRadius);
    _ssaoBias          = config.getOr<float>(RUNTIME_CONFIG_DOCUMENT, "render.deferred.ssao.bias", _ssaoBias);
    _ssaoPower         = config.getOr<float>(RUNTIME_CONFIG_DOCUMENT, "render.deferred.ssao.power", _ssaoPower);
    _ssaoIntensity     = config.getOr<float>(RUNTIME_CONFIG_DOCUMENT, "render.deferred.ssao.intensity", _ssaoIntensity);
    _bSSAOBlurEnabled  = config.getOr<bool>(RUNTIME_CONFIG_DOCUMENT, "render.deferred.ssao.blur", _bSSAOBlurEnabled);
    if (_ssaoStage) {
        _ssaoStage->setBlurEnabled(_bSSAOBlurEnabled);
    }
    _bEnablePBRDiffuseIBL  = config.getOr<bool>(RUNTIME_CONFIG_DOCUMENT, "render.deferred.light.enablePBRDiffuseIBL", _bEnablePBRDiffuseIBL);
    _bEnablePBRSpecularIBL = config.getOr<bool>(RUNTIME_CONFIG_DOCUMENT, "render.deferred.light.enablePBRSpecularIBL", _bEnablePBRSpecularIBL);

    _postProcessStage.getState() = postprocess_settings::loadRuntimeSettings(_postProcessStage.getState());
    // Same shape as the AA mode: one loader, one key namespace, absent keys keep
    // whatever the settings struct already holds.
    _fog = fog_settings::loadRuntimeSettings(_fog);
    if (_fogStage) {
        _fogStage->setSettings(_fog);
    }

    const ShadowSettings baselineShadowSettings = _shadowSettings ? *_shadowSettings : currentShadowSettings();
    ShadowSettings shadowSettings = shadow_settings::loadRuntimeSettings(baselineShadowSettings);
    if (_automationShadowOverrides) {
        shadow_settings::applyAutomationOverrides(*_automationShadowOverrides, shadowSettings);
    }
    if (_shadowSettings) {
        *_shadowSettings = shadowSettings;
    }
    _frameShadowSettings = shadowSettings;
}

void DeferredRenderPipeline::appendRenderTargetEntries(RenderTargetCatalog& catalog) const
{
    catalog.entries.push_back({
        .label            = "Deferred GBuffer",
        .owner            = RenderTargetCatalog::Entry::EOwner::DeferredGBuffer,
        .colorFormats     = buildGBufferSnapshotFormats().colorFormats,
        .depthFormat      = buildGBufferSnapshotFormats().depthFormat,
        .extent           = _gBufferRTSpec.extent,
        .frameBufferCount = 1,
    });
    catalog.entries.push_back({
        .label            = "Deferred View",
        .owner            = RenderTargetCatalog::Entry::EOwner::DeferredView,
        .colorFormats     = buildViewSnapshotFormats().colorFormats,
        .depthFormat      = buildViewSnapshotFormats().depthFormat,
        .extent           = _viewRTSpec.extent,
        .frameBufferCount = 1,
    });
    catalog.entries.push_back({
        .label               = "Deferred Shadow",
        .owner               = RenderTargetCatalog::Entry::EOwner::DeferredShadow,
        .depthFormat         = _resourceContext.shadowMaps().depthFormat,
        .depthAttachmentView = _resourceContext.shadowMaps().directionalResource ? _resourceContext.shadowMaps().directionalResource->getImageViewShared() : nullptr,
        .extent              = _resourceContext.shadowMaps().directionalExtent,
        .frameBufferCount    = 1,
    });
}

void DeferredRenderPipeline::appendTargetRequests(
    const SceneRenderPlan& plan,
    std::vector<ViewTargetRequest>& out) const
{
    const RenderPipelineSettings settings = resolveSettings();
    const auto gBufferFormats = buildGBufferSnapshotFormats();
    for (const SceneViewTask& task : plan.viewTasks) {
        if (task.desc.viewId == 0 || !task.output.hasExtent()) {
            continue;
        }
        ViewTargetRequest request{
            .viewId   = task.desc.viewId,
            .pipeline = ERenderPipelineKind::Deferred,
            .extent   = task.output.extent,
            .attachments = {
                {EViewAttachment::SceneColor, _viewColorFormat, _viewRTSpec.attachments.colorAttach.front().usage},
                {EViewAttachment::SceneDepth, _sharedDepthFormat, _gBufferRTSpec.attachments.depthAttach->usage, ESampleCount::Sample_1, true},
                {EViewAttachment::DisplayColor, POSTPROCESS_COLOR_FORMAT, EImageUsage::ColorAttachment | EImageUsage::Sampled | EImageUsage::TransferSrc},
                {EViewAttachment::EntityId, EFormat::R32_UINT, EImageUsage::ColorAttachment | EImageUsage::TransferSrc},
                {EViewAttachment::GBuffer0, gBufferFormats.colorFormats[0], _gBufferRTSpec.attachments.colorAttach[0].usage},
                {EViewAttachment::GBuffer1, gBufferFormats.colorFormats[1], _gBufferRTSpec.attachments.colorAttach[1].usage},
                {EViewAttachment::GBuffer2, gBufferFormats.colorFormats[2], _gBufferRTSpec.attachments.colorAttach[2].usage},
                {EViewAttachment::GBuffer3, gBufferFormats.colorFormats[3], _gBufferRTSpec.attachments.colorAttach[3].usage},
            },
        };
        if (settings.bSSAOEnabled) {
            request.attachments.push_back({EViewAttachment::SSAO, SSAOStage::AO_FORMAT, EImageUsage::ColorAttachment | EImageUsage::Sampled});
        }
        if (isGradingEnabled() && settings.postProcessing.bEnableBloom) {
            request.attachments.push_back({EViewAttachment::BloomExtract, BloomPostprocessing::BLOOM_FORMAT, EImageUsage::ColorAttachment | EImageUsage::Sampled});
            request.attachments.push_back({EViewAttachment::BloomBlur, BloomPostprocessing::BLOOM_FORMAT, EImageUsage::ColorAttachment | EImageUsage::Sampled});
            request.attachments.push_back({EViewAttachment::BloomComposite, BloomPostprocessing::BLOOM_FORMAT, EImageUsage::ColorAttachment | EImageUsage::Sampled});
        }
        out.push_back(std::move(request));
    }
}

void DeferredRenderPipeline::setDeferredSharedDepthFormat(EFormat::T format)
{
    bool bDepthFormatChanged = false;
    if (_gBufferRTSpec.attachments.depthAttach.has_value() && _gBufferRTSpec.attachments.depthAttach->format != format) {
        _gBufferRTSpec.attachments.depthAttach->format = format;
        bDepthFormatChanged                            = true;
    }
    if (bDepthFormatChanged) {
        _sharedDepthFormat = format;
        markPendingResourceRefresh(EDeferredPendingResourceRefresh::SharedDepth);
    }
}

bool DeferredRenderPipeline::setRenderTargetDepthFormat(
    RenderTargetCatalog::Entry::EOwner owner,
    EFormat::T format)
{
    switch (owner) {
    case RenderTargetCatalog::Entry::EOwner::DeferredGBuffer:
    case RenderTargetCatalog::Entry::EOwner::DeferredView:
        setDeferredSharedDepthFormat(format);
        return true;
    case RenderTargetCatalog::Entry::EOwner::DeferredShadow:
        if (_shadowDepthFormat != format) {
            _shadowDepthFormat = format;
            requestShadowResourceRefresh();
        }
        return true;
    default:
        return false;
    }
}

bool DeferredRenderPipeline::setRenderTargetColorFormat(RenderTargetCatalog::Entry::EOwner owner,
                                                        uint32_t attachmentIndex,
                                                        EFormat::T format)
{
    bool bFormatChanged = false;
    switch (owner) {
    case RenderTargetCatalog::Entry::EOwner::DeferredGBuffer:
        if (attachmentIndex >= _gBufferRTSpec.attachments.colorAttach.size()) {
            return false;
        }
        if (_gBufferRTSpec.attachments.colorAttach[attachmentIndex].format != format) {
            _gBufferRTSpec.attachments.colorAttach[attachmentIndex].format = format;
            bFormatChanged                                                 = true;
        }
        if (bFormatChanged) {
            markPendingResourceRefresh(EDeferredPendingResourceRefresh::GBufferAttachments);
        }
        break;
    case RenderTargetCatalog::Entry::EOwner::DeferredView:
        if (attachmentIndex >= _viewRTSpec.attachments.colorAttach.size()) {
            return false;
        }
        if (_viewRTSpec.attachments.colorAttach[attachmentIndex].format != format) {
            _viewRTSpec.attachments.colorAttach[attachmentIndex].format = format;
            bFormatChanged                                                  = true;
        }
        if (bFormatChanged) {
            _viewColorFormat = _viewRTSpec.attachments.colorAttach[0].format;
            markPendingResourceRefresh(EDeferredPendingResourceRefresh::ViewAttachments);
        }
        break;
    default:
        return false;
    }
    return true;
}

void DeferredRenderPipeline::markPendingResourceRefresh(EDeferredPendingResourceRefresh refresh)
{
    _pendingResourceRefreshMask |= static_cast<uint32_t>(refresh);
}

bool DeferredRenderPipeline::hasPendingResourceRefresh(EDeferredPendingResourceRefresh refresh) const
{
    return (_pendingResourceRefreshMask & static_cast<uint32_t>(refresh)) != 0;
}

void DeferredRenderPipeline::clearPendingResourceRefresh(EDeferredPendingResourceRefresh refresh)
{
    _pendingResourceRefreshMask &= ~static_cast<uint32_t>(refresh);
}

void DeferredRenderPipeline::requestShadowResourceRefresh()
{
    markPendingResourceRefresh(EDeferredPendingResourceRefresh::ShadowResources);
}

void DeferredRenderPipeline::applyPendingResourceRefreshes()
{
    if (hasPendingResourceRefresh(EDeferredPendingResourceRefresh::ShadowResources) && _render) {
        const auto shadowSettings = currentShadowSettings();
        destroyShadowResources();

        if (shadowSettings.isEnabled()) {
            initShadowResources();
            if (!_shadowStage && _resourceContext.shadowMaps().isValid()) {
                _shadowStage = ya::makeShared<ShadowStage>();
                _shadowStage->init(_render);
            }
            if (_shadowStage && _resourceContext.shadowMaps().isValid()) {
                _shadowStage->refreshShadowResources(_resourceContext.shadowMaps().directionalResource,
                                                    _resourceContext.shadowMaps().pointResource,
                                                    _resourceContext.shadowMaps().spotResource,
                                                    _resourceContext.shadowMaps().depthFormat,
                                                    _resourceContext.shadowMaps().directionalExtent,
                                                    _resourceContext.shadowMaps().pointExtent,
                                                    _resourceContext.shadowMaps().spotExtent);
            }
        }

        clearPendingResourceRefresh(EDeferredPendingResourceRefresh::ShadowResources);
        syncShadowSettings();
    }

    if (hasPendingResourceRefresh(EDeferredPendingResourceRefresh::SharedDepth)) {
        clearPendingResourceRefresh(EDeferredPendingResourceRefresh::SharedDepth);
    }

    if (hasPendingResourceRefresh(EDeferredPendingResourceRefresh::GBufferAttachments)) {
        clearPendingResourceRefresh(EDeferredPendingResourceRefresh::GBufferAttachments);
    }

    if (hasPendingResourceRefresh(EDeferredPendingResourceRefresh::ViewAttachments)) {
        clearPendingResourceRefresh(EDeferredPendingResourceRefresh::ViewAttachments);
    }
}

// ═══════════════════════════════════════════════════════════════════════
// Init / Shutdown
// ═══════════════════════════════════════════════════════════════════════

void DeferredRenderPipeline::init(const InitDesc& desc)
{
    shutdown();

    initPipelineState(desc);
    initStages();
}

void DeferredRenderPipeline::initPipelineState(const InitDesc& desc)
{
    _render                       = desc.render;
    _graphExecutor                = _render ? std::make_unique<RenderGraphExecutor>(*_render->getResourceFactory(), "Deferred") : nullptr;
    _shadowSettings               = desc.shadowSettings;
    _automationShadowOverrides    = desc.automationShadowOverrides;
    _environmentLightingDSL       = desc.environmentLightingDSL;
    _debugRenderSystem            = desc.debugRenderSystem;
    _pendingSettings.reset();
    _pendingResourceRefreshMask   = 0;
    if (_shadowSettings) {
        _frameShadowSettings = *_shadowSettings;
    }
    
    // Initialize resource context
    _resourceContext.init(_render);
    
    loadPersistentSettings();
    YA_CORE_ASSERT(_render, "DeferredRenderPipeline requires a valid render backend");
    _defaultSkyboxMesh = PrimitiveMeshCache::get().getMesh(EPrimitiveGeometry::Cube);
    YA_CORE_ASSERT(_defaultSkyboxMesh != nullptr, "DeferredRenderPipeline requires default skybox cube mesh");
    resolveRuntimeFormats();

    Extent2D extent{
        .width  = static_cast<uint32_t>(desc.viewWidth),
        .height = static_cast<uint32_t>(desc.viewHeight),
    };

    initRenderTargetSpecs(extent);
    _entityIdPass.init(_render,
                       EFormat::R32_UINT,
                       _sharedDepthFormat,
                       _resourceContext.frameResources()->getSkinningDSL());
    _debugNormalPass.init(_render,
                          _viewColorFormat,
                          _sharedDepthFormat,
                          _resourceContext.frameResources()->getSkinningDSL());
    if (currentShadowSettings().isEnabled()) {
        initShadowResources();
    }

    _postProcessStage.init(PostProcessingStage::InitDesc{
        .render      = _render,
        .colorFormat = POSTPROCESS_COLOR_FORMAT,
        .width       = extent.width,
        .height      = extent.height,
    });
}

void DeferredRenderPipeline::initStages()
{
    if (_resourceContext.shadowMaps().isValid()) {
        _shadowStage = ya::makeShared<ShadowStage>();
        _shadowStage->init(_render);
        if (_resourceContext.shadowMaps().isValid()) {
                _shadowStage->refreshShadowResources(_resourceContext.shadowMaps().directionalResource,
                                                    _resourceContext.shadowMaps().pointResource,
                                                    _resourceContext.shadowMaps().spotResource,
                                                    _resourceContext.shadowMaps().depthFormat,
                                                    _resourceContext.shadowMaps().directionalExtent,
                                                    _resourceContext.shadowMaps().pointExtent,
                                                    _resourceContext.shadowMaps().spotExtent);
        }
    }

    auto* frameResources = _resourceContext.frameResources();
    YA_CORE_ASSERT(frameResources, "Frame resources not initialized");

    _gBufferStage = ya::makeShared<GBufferStage>();
    _gBufferStage->init(
        _render,
        frameResources->getFrameAndLightDSL(),
        frameResources->getSkinningDSL());

    _ssaoStage = ya::makeShared<SSAOStage>();
    _ssaoStage->init(_render, frameResources->getSSAOFrameDSL());
    _ssaoStage->setSettings(_ssaoRadius, _ssaoBias, _ssaoPower, _ssaoIntensity);
    _ssaoStage->setBlurEnabled(_bSSAOBlurEnabled);

    _taaStage = ya::makeShared<TaaStage>();
    _taaStage->init(_render);
    _taaStage->setEnabled(_antiAliasing == EAntiAliasing::TAA);
    _postProcessStage.setAntiAliasing(_antiAliasing);
    _taaStage->setHistoryBlend(_taaHistoryBlend);
    _taaStage->setVarianceClipGamma(_taaVarianceClipGamma);

    _ssrStage = ya::makeShared<SSRStage>();
    _ssrStage->init(_render);
    _ssrStage->setSettings(_ssrMaxDistance, _ssrThickness, _ssrIntensity, _ssrFadeEdge,
                           static_cast<uint32_t>(std::max(_ssrStepCount, 1.0f)),
                           _ssrMinStartOffset, _ssrAllowOffscreenRays);
    _ssrStage->setEnabled(_bEnableSSR);
    _screenSpaceEffects.add(_ssrStage.get());

    _fogStage = ya::makeShared<FogStage>();
    _fogStage->init(_render);
    _fogStage->setSettings(_fog);
    // Registered at BeforeBloom: the effect exists so the point has a real user,
    // and so the pass order is visible where the effects are listed.
    _screenSpaceEffects.add(_fogStage.get());

    _lightStage = ya::makeShared<LightStage>();
    _lightStage->setup(LightStage::SharedInputs{
        .frameAndLightDSL = frameResources->getFrameAndLightDSL(),
    });
    _lightStage->setEnvironmentLightingInput(LightStage::EnvironmentLightingInput{
        .environmentLightingDSL = _environmentLightingDSL,
    });
    _lightStage->init(_render);
    _lightStage->setIBLSettings(_bEnablePBRDiffuseIBL, _bEnablePBRSpecularIBL);
    syncShadowSettings();

    // The deferred transparent segment reuses Forward's PBR/Phong/Unlit shading
    // contract; init with the transparent target (one colour, no depth writes) so
    // the twins the passes build already match it.
    const PipelineRenderingInfo transparentPRI{
        .label                  = "Deferred Transparent 3D",
        .colorAttachmentFormats = {_viewColorFormat},
        .depthAttachmentFormat  = _sharedDepthFormat,
    };
    _litPasses.init(ForwardLitPasses::InitDesc{
        .render                = _render,
        .pipelineRenderingInfo = transparentPRI,
        .shadowState           = buildShadowState(),
        .skinningDSL           = frameResources->getSkinningDSL(),
        .shadowDSL             = _lightStage->getShadowDSL(),
    });
    _unlitPass.init(ForwardUnlitPass::InitDesc{
        .render                = _render,
        .pipelineRenderingInfo = transparentPRI,
        .skinningDSL           = frameResources->getSkinningDSL(),
    });
    ForwardFrameLayouts litLayouts = _litPasses.getFrameLayouts();
    litLayouts.unlitFrame          = _unlitPass.getFrameLayout();
    frameResources->setLitFrameLayouts(litLayouts);
    _bLitPassesReady = true;

    _overlayStage = ya::makeShared<ViewOverlayStage>();
    _overlayStage->setShowWorldGrid(_bShowWorldGrid);
    _overlayStage->setDebugRenderSystem(_debugRenderSystem);
    _overlayStage->init(_render, frameResources->getSkyboxFrameDSL());

    _spriteStage = ya::makeShared<Sprite2DStage>();
    _spriteStage->init(_render);

    // The voxel probe is a diagnostic sink: it owns its pipelines, but no device
    // memory is allocated until an automation recording arms a frame (see
    // WorldProbePass::ensureResources), so the normal game path pays nothing.
    _worldProbe = ya::makeShared<WorldProbePass>();
    _worldProbe->init(_render);

    refreshGBufferStageState();
    refreshViewStageState();
}

void DeferredRenderPipeline::shutdown()
{
    if (_worldProbe) {
        _worldProbe->destroy();
        _worldProbe.reset();
    }
    _entityIdPass.destroy();
    _debugNormalPass.destroy();
    _postProcessStage.shutdown();

    _pendingResourceRefreshMask      = 0;
    if (_ssaoStage) {
    }
    _graphExecutor.reset();

    if (_spriteStage) {
        _spriteStage->destroy();
        _spriteStage.reset();
    }
    if (_overlayStage) {
        _overlayStage->destroy();
        _overlayStage.reset();
    }
    if (_lightStage) {
        _lightStage->destroy();
        _lightStage.reset();
    }
    _litPasses.destroy();
    _unlitPass.destroy();
    _bLitPassesReady = false;
    if (_ssaoStage) {
        _ssaoStage->destroy();
        _ssaoStage.reset();
    }
    if (_ssrStage) {
        _ssrStage->destroy();
        _ssrStage.reset();
    }

    if (_fogStage) {
        _fogStage->destroy();
        _fogStage.reset();
    if (_taaStage) {
        _taaStage->destroy();
        _taaStage.reset();
    }
    }
    _screenSpaceEffects.clear();
    if (_gBufferStage) {
        _gBufferStage->destroy();
        _gBufferStage.reset();
    }

    // Shutdown resource context (includes frame resources and shadow maps)
    _resourceContext.shutdown();

    destroyShadowResources();
    _defaultSkyboxMesh = nullptr;
    _pendingSettings.reset();
    _environmentLightingDSL.reset();
    _debugRenderSystem = nullptr;
    _render                       = nullptr;
}


// ═══════════════════════════════════════════════════════════════════════
// Family graph
// ═══════════════════════════════════════════════════════════════════════

namespace
{

RenderPipelineFrameContext makeDeferredViewFrameContext(const ViewFamilyRecordContext& ctx,
                                                        const PreparedView& recording)
{
    // The View's own declaration and prepared data are the camera; there is no
    // host packet to copy and override field by field.
    const Extent2D viewExtent = recording.task ? recording.task->output.extent : Extent2D{};
    return RenderPipelineFrameContext{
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
}

struct DeferredFamilyViewBranch
{
    RenderPipelineFrameContext            frame{};
    RenderStageContext                    stageCtx{};
    /// The View's own shadow preparation result, carried from prepare to the
    /// graph build so the shadow stage needs no "current View".
    ShadowPreparedView                    shadowPrepared{};
    uint32_t                              vpW = 0;
    uint32_t                              vpH = 0;
    ViewOverlayStage::FrameInputs     overlayInputs{};
    EnvironmentLightingSceneResources     environmentLighting{};
    DescriptorSetHandle                   environmentLightingDS{};
    FrameContext                          postContext{};
    DeferredFrameGraphResources           graphResources{};
    ViewTargetLease                       targets{};
};

} // namespace

void DeferredRenderPipeline::beginSubmission()
{
    // Submission-scoped warmup: pending settings land once, then every stage's
    // PSO beginFrame runs once per submission instead of once per View.
    applyPendingSettings();
    applyPendingResourceRefreshes();
    if (_gBufferStage) {
        _gBufferStage->beginFrame();
    }
    _postProcessStage.beginFrame();
    if (_bEnableSSAO && _ssaoStage) {
        _ssaoStage->beginFrame();
    }
    if (_bEnableSSR && _ssrStage) {
        _ssrStage->beginFrame();
    }

    if (_fogStage) {
        _fogStage->beginFrame();
    if (_taaStage) {
        // The per-View history identity is resolved while the graph is built; this
        // is the submission-scoped pass that drops Views nobody declares anymore.
        _taaStage->beginFrame();
    }
    }
    if (_lightStage) {
        _lightStage->beginFrame();
    }
    if (_overlayStage) {
        _overlayStage->beginFrame();
    }
}

ViewFamilyRenderResult DeferredRenderPipeline::recordFamily(const ViewFamilyRecordContext& ctx)
{
    YA_PROFILE_FUNCTION();

    ViewFamilyRenderResult result;
    if (ctx.family) {
        result.key = ctx.family->key;
    }
    if (!ctx.cmdBuf || !ctx.submission || !ctx.submission->isRecording()) {
        return result;
    }

    ctx.cmdBuf->debugBeginLabel("Deferred Family");
    YA_PERF_SCOPE(perf::sample::deferredTick(), perf::metric::cpuTimeMs(), perf::domain::render());

    // A family exists because a Scene has content and a View declared it, so an
    // empty family is not a tick to synthesize a View for: there is no View id,
    // no output identity and no declared geometry to record into.
    std::vector<PreparedView> recordings = ctx.views;
    if (recordings.empty()) {
        return result;
    }

    RenderGraph graph;
    std::vector<DeferredFamilyViewBranch> liveBranches;
    liveBranches.reserve(recordings.size());
    std::optional<RGPassHandle> familyPredecessor;
    bool preparedSkinning = false;

    for (const PreparedView& recording : recordings) {
        DeferredFamilyViewBranch branch;
        branch.frame = makeDeferredViewFrameContext(ctx, recording);
        if (shouldSkipView(branch.frame)) {
            continue;
        }
        branch.targets = ctx.targets && recording.task
            ? ctx.targets->lease(recording.task->desc.viewId)
            : ViewTargetLease{};
        if (!branch.targets || !ctx.submission->retain(branch.targets.allocation)) {
            YA_CORE_ERROR("Deferred View {} has no prepared target lease",
                          recording.task ? recording.task->desc.viewId : 0);
            continue;
        }

        beginViewRecording(branch.frame, branch.targets, branch.stageCtx, branch.vpW, branch.vpH);
        syncFrameSettings(branch.frame);
        applyPendingResourceRefreshes();
        branch.shadowPrepared = prepareShadowPass(branch.frame, branch.stageCtx);

        if (!preparedSkinning) {
            RenderViewRecordingContext view = branch.frame.view;
            auto* frameResources = _resourceContext.frameResources();
            if (!frameResources || !frameResources->prepareSkinning(*branch.frame.submission, view)) {
                continue;
            }
            preparedSkinning = true;
        }

        branch.overlayInputs = buildOverlayFrameInputs(
            branch.frame, branch.environmentLighting, branch.environmentLightingDS);
        liveBranches.push_back(std::move(branch));
        DeferredFamilyViewBranch& live = liveBranches.back();
        if (!buildViewGraph(
                graph,
                live.frame,
                live.stageCtx,
                live.shadowPrepared,
                live.vpW,
                live.vpH,
                live.overlayInputs,
                live.environmentLighting,
                live.environmentLightingDS,
                live.postContext,
                live.graphResources,
                live.targets,
                familyPredecessor)) {
            liveBranches.pop_back();
            continue;
        }
        familyPredecessor = graph.lastPassHandle();
    }

    if (liveBranches.empty()) {
        ctx.cmdBuf->debugEndLabel();
        return result;
    }

    YA_CORE_ASSERT(_graphExecutor != nullptr, "DeferredRenderPipeline graph executor is not initialized");
    RGCompiledGraph compiled{};
    RenderGraphExecutionResult execution;
    if (!_graphExecutor->prepare(graph, compiled, &execution)) {
        ctx.cmdBuf->debugEndLabel();
        return result;
    }

    for (const DeferredFamilyViewBranch& branch : liveBranches) {
        const uint64_t viewId = branch.frame.view.task ? branch.frame.view.task->desc.viewId : 0;
        auto output = collectViewOutput(
            execution, branch.graphResources, branch.frame.view.task, viewId, branch.frame.bDebugExportsRequested);
        output.targets = branch.targets.allocation;
        output.allocationGeneration = branch.targets.allocation ? branch.targets.allocation->generation : 0;
        result.views.push_back(std::move(output));
    }

    if (!_graphExecutor->executeCompiled(graph, compiled, *ctx.cmdBuf)) {
        result.views.clear();
    }
    else {
        result.topology = graph.describeCompiledTopology(compiled);
    }

    ctx.cmdBuf->debugEndLabel();
    return result;
}

bool DeferredRenderPipeline::shouldSkipView(const RenderPipelineFrameContext& frame) const
{
    YA_CORE_ASSERT(frame.cmdBuf, "DeferredRenderPipeline requires a command buffer");
    return frame.view.viewExtent.width == 0 || frame.view.viewExtent.height == 0 ||
           !frame.view.frameData;
}

void DeferredRenderPipeline::beginViewRecording(const RenderPipelineFrameContext& frame,
                                                const ViewTargetLease&            targets,
                                                RenderStageContext&               stageCtx,
                                                uint32_t&                         vpW,
                                                uint32_t&                         vpH)
{
    captureShadowSettings(frame);

    vpW = frame.view.viewExtent.width;
    vpH = frame.view.viewExtent.height;

    _lastPointLightCount = frame.view.frameData->numLightInstances;
    _lastDrawCount       = static_cast<uint32_t>(frame.view.frameData->totalDrawCount());

    ViewCameraData camera = frame.view.frameData
                                ? makeViewCameraData(*frame.view.frameData, {.width = vpW, .height = vpH})
                                : ViewCameraData{};

    // TAA's sub-pixel offset, and the only place it enters the frame. The jitter
    // lives in the *recording* camera -- the one every 3D stage projects with --
    // and never in the View's declared matrices, so the passes that must not move
    // (picking, debug overlays, postprocess) keep the exact projection their
    // owners declared. `targets` is part of the condition because a View that
    // cannot resolve must not be jittered either: a wobbling image without a
    // resolve is strictly worse than no effect.
    const bool bResolveTaaThisFrame = _taaStage && _taaStage->isEnabled() &&
                                      static_cast<bool>(targets) && vpW > 0 && vpH > 0;
    if (bResolveTaaThisFrame)
    {
        const TaaJitter jitter = makeTaaJitter(frame.frame ? frame.frame->hostTick : 0, {vpW, vpH});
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
        .viewExtent = {.width = vpW, .height = vpH},
        .derivedScene   = frame.derivedScene,
    };
}

void DeferredRenderPipeline::captureShadowSettings(const RenderPipelineFrameContext& frame)
{
    if (frame.frame && frame.frame->shadowSettings) {
        _frameShadowSettings = *frame.frame->shadowSettings;
    }
    else if (_shadowSettings) {
        _frameShadowSettings = *_shadowSettings;
    }
}

ViewOverlayStage::FrameInputs DeferredRenderPipeline::buildOverlayFrameInputs(
    const RenderPipelineFrameContext& frame,
    EnvironmentLightingSceneResources& environmentLighting,
    DescriptorSetHandle& environmentLightingDS) const
{
    // The View's own scene resources, resolved before recording began: this pass
    // binds the Scene its View declared instead of asking which one is current.
    Scene* activeScene = frame.derivedScene;
    const RenderViewSceneResources& sceneResources =
        frame.view.frameData ? frame.view.frameData->sceneResources : RenderViewSceneResources{};
    environmentLighting   = sceneResources.environmentLightingResources;
    environmentLightingDS = sceneResources.environmentLightingDescriptorSet;

    ViewOverlayStage::FrameInputs frameInputs{};
    if (!_overlayStage) {
        return frameInputs;
    }

    auto* envProcessor = sceneResources.environmentLighting;

    if (activeScene) {
        const float viewHeight = static_cast<float>(frame.view.viewExtent.height);
        if (viewHeight > 0.0f) {
            for (const auto& [entity, billboard, transform] : activeScene->getRegistry().view<BillboardComponent, TransformComponent>().each()) {
                if (!billboard.bVisible) {
                    continue;
                }

                // Same gate the mesh buckets use: the component says which
                // feature it belongs to, the view says which features it draws.
                // A generated editor companion therefore disappears from a game
                // view without the component knowing about views at all.
                if (!rendersFeature(billboard.features, frame.view.frameData->viewFeatures)) {
                    continue;
                }

                const glm::vec3 worldCenter = transform.getWorldPosition();
                const float distance        = glm::length(frame.view.frameData->cameraPos - worldCenter);
                if (distance <= std::numeric_limits<float>::epsilon()) {
                    continue;
                }

                // Authored world size. Perspective makes it look smaller when far;
                // the quad is not resized from camera distance or FOV.
                const float size = billboard.minWorldScale;
                if (size <= 0.0f) {
                    continue;
                }

                ViewOverlayStage::FrameInputs::BillboardInput input{};
                input.worldCenter    = worldCenter;
                input.worldDirection = billboard.worldDirection;
                input.worldSize      = glm::vec2(size, size);
                input.tint           = billboard.tint;
                input.entityId       = static_cast<uint32_t>(entity);
                if (billboard.image.isReady()) {
                    input.textureBinding = ya::slotToTextureBinding(billboard.image);
                }
                frameInputs.billboards.push_back(std::move(input));
            }
        }

        const auto& dirView = activeScene->getRegistry().view<TransformComponent, DirectionComponent>();
        for (auto entity : dirView) {
            const auto& [tc, direction] = dirView.get(entity);
            (void)direction;
            frameInputs.directionGizmos.push_back(buildDirectionGizmoInput(tc));
        }
    }

    if (activeScene && envProcessor) {
        const auto* skyboxState = envProcessor->findFirstSceneSkyboxState(activeScene);
        if (skyboxState && skyboxState->hasRenderableCubemap()) {
            frameInputs.skybox.descriptorSet = sceneResources.skyboxDescriptorSet;
            frameInputs.skybox.mesh          = _defaultSkyboxMesh;
            for (const auto& [entity, sc, mc] : activeScene->getRegistry().view<SkyboxComponent, MeshRendererComponent>().each()) {
                if (mc.isMeshResolved() && mc.getMesh()) {
                    frameInputs.skybox.mesh = mc.getMesh();
                }
                break;
            }
            frameInputs.skybox.bAvailable = frameInputs.skybox.descriptorSet && frameInputs.skybox.mesh;
        }
    }

    return frameInputs;
}

RenderViewOutput DeferredRenderPipeline::collectViewOutput(
    const RenderGraphExecutionResult& result,
    const DeferredFrameGraphResources& graphResources,
    const SceneViewTask* task,
    uint64_t viewId,
    bool bExportDebugTargets) const
{
    RenderViewOutput output;
    if (task) {
        output.desc = task->output;
    }
    output.desc.viewId = viewId != 0 ? viewId : (task ? task->desc.viewId : 0);
    if (!output.desc.hasExtent()) {
        output.desc.extent = task ? task->output.extent : Extent2D{};
    }

    output.color    = result.getExportedTextureShared(makeViewGraphName(deferred_graph_exports::viewColor, viewId));
    output.depth    = result.getExportedTextureShared(makeViewGraphName(deferred_graph_exports::gBufferDepth, viewId));
    output.entityId = result.getExportedTextureShared(makeViewGraphName(deferred_graph_exports::entityId, viewId));

    // Inspector-only outputs: with this View not exporting, the graph never
    // published these names this frame, so looking them up would only build a
    // string and miss. Nobody is looking at this View, and its frame pays
    // nothing for the targets it did not ask for.
    if (bExportDebugTargets) {
        output.ssao = graphResources.textures.ssao.has_value()
            ? result.getExportedTextureShared(makeViewGraphName(deferred_graph_exports::ssao, viewId))
            : nullptr;
        for (uint32_t attachmentIndex = 0;
             attachmentIndex < std::size(deferred_graph_exports::gBufferColor);
             ++attachmentIndex) {
            output.gBufferColors[attachmentIndex] = result.getExportedTextureShared(
                makeViewGraphName(deferred_graph_exports::gBufferColor[attachmentIndex], viewId));
        }
        output.ssrReflection = result.getExportedTextureShared(
            makeViewGraphName(SSRStage::kReflectionExportName, viewId));
        output.bloomExtract = result.getExportedTextureShared(makeViewGraphName(BloomPostprocessing::kExtractExportName, viewId));
        output.bloomBlur    = result.getExportedTextureShared(makeViewGraphName(BloomPostprocessing::kBlurPongExportName, viewId));
        if (!output.bloomBlur) {
            output.bloomBlur = result.getExportedTextureShared(makeViewGraphName(BloomPostprocessing::kBlurPingExportName, viewId));
        }
        output.bloomComposite = result.getExportedTextureShared(makeViewGraphName(BloomPostprocessing::kOutputExportName, viewId));
    }

    const auto postprocess = graphResources.textures.postprocessOutput.has_value()
        ? result.getExportedTextureShared(makeViewGraphName(PostProcessingStage::kOutputExportName, viewId))
        : nullptr;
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

DeferredAttachmentFormats DeferredRenderPipeline::buildGBufferSnapshotFormats() const
{
    return buildDeferredFormatsFromSpec(_gBufferRTSpec);
}

DeferredAttachmentFormats DeferredRenderPipeline::buildViewSnapshotFormats() const
{
    DeferredAttachmentFormats formats = buildDeferredFormatsFromSpec(_viewRTSpec);
    formats.depthFormat               = buildGBufferSnapshotFormats().depthFormat;
    return formats;
}

EFormat::T DeferredRenderPipeline::getViewColorFormat() const
{
    if (_viewRTSpec.attachments.colorAttach.empty()) {
        return EFormat::Undefined;
    }
    return _viewRTSpec.attachments.colorAttach.front().format;
}

EFormat::T DeferredRenderPipeline::getViewDepthFormat() const
{
    return buildGBufferSnapshotFormats().depthFormat.value_or(EFormat::Undefined);
}

void DeferredRenderPipeline::refreshGBufferStageState()
{
    if (_ssaoStage) {
        _ssaoStage->refreshPipelineFormat();
    }

    if (_gBufferStage) {
        _gBufferStage->refreshPipelineFormats(buildGBufferSnapshotFormats());
    }

    if (_lightStage) {
        auto* frameResources = _resourceContext.frameResources();
        _lightStage->setup(LightStage::SharedInputs{
            .frameAndLightDSL = frameResources ? frameResources->getFrameAndLightDSL() : nullptr,
        });
    }
}

void DeferredRenderPipeline::refreshViewStageState()
{
    if (_lightStage) {
        _lightStage->refreshPipelineFormats(buildViewSnapshotFormats());
    }

    if (_overlayStage) {
        _overlayStage->refreshPipelineFormats(buildViewSnapshotFormats());
    }

    if (_taaStage) {
        // The resolved image is written with the View colour format and read back
        // as the next frame's colour, so it is compiled against that format.
        _taaStage->refreshPipelineFormat(_viewColorFormat);
    }

    if (_ssrStage) {
        // SSR writes back into the View colour stream, so its target format is
        // the View colour format itself.
        const auto formats = buildViewSnapshotFormats();
        _ssrStage->refreshPipelineFormat(formats.colorFormats.empty() ? EFormat::Undefined
                                                                      : formats.colorFormats.front());
    }

    if (_fogStage) {
        // The fog writes a replacement image in the View colour format.
        const auto formats = buildViewSnapshotFormats();
        _fogStage->refreshPipelineFormat(formats.colorFormats.empty() ? EFormat::Undefined
                                                                     : formats.colorFormats.front());
    }

    if (_spriteStage) {
        // Sprites draw into the View's color attachment with the GBuffer depth;
        // refreshViewStageState already reports exactly that pair.
        const auto formats = buildViewSnapshotFormats();
        _spriteStage->refreshPipelineFormats(
            formats.colorFormats.empty() ? EFormat::Undefined : formats.colorFormats.front(),
            formats.depthFormat.value_or(EFormat::Undefined));
    }

    if (_bLitPassesReady) {
        // The transparent segment draws into the View colour with the shared
        // depth; rebuild its twins if either target format changed.
        const auto       formats     = buildViewSnapshotFormats();
        const EFormat::T colorFormat = formats.colorFormats.empty() ? _viewColorFormat : formats.colorFormats.front();
        const EFormat::T depthFormat = formats.depthFormat.value_or(_sharedDepthFormat);
        _litPasses.refreshTransparentFormats(colorFormat, depthFormat);
        _unlitPass.refreshTransparentFormats(colorFormat, depthFormat);
    }
}

void DeferredRenderPipeline::syncFrameSettings(const RenderPipelineFrameContext&)
{
    if (_ssaoStage) {
        _ssaoStage->setSettings(_ssaoStage->getRadius(),
                                _ssaoStage->getBias(),
                                _ssaoStage->getPower(),
                                _ssaoStage->getIntensity());
        _ssaoStage->setBlurEnabled(_bSSAOBlurEnabled);
    }

    if (_ssrStage) {
        _ssrStage->setSettings(_ssrStage->getMaxDistance(),
                               _ssrStage->getThickness(),
                               _ssrStage->getIntensity(),
                               _ssrStage->getFadeEdge(),
                               _ssrStage->getStepCount(),
                               _ssrStage->getMinStartOffset(),
                               _ssrStage->isAllowOffscreenRays());
    }

    const auto     shadowSettings           = currentShadowSettings();
    const uint32_t shadowedPointLightBudget = shadowSettings.getEffectivePointLightCount();
    const uint32_t desiredShadowResolution  = std::max(shadowSettings.resolution, 1u);
    if (shadowSettings.isEnabled()) {
        const auto& shadowMaps = _resourceContext.shadowMaps();
        const bool bShadowResolutionDirty = !shadowMaps.isValid() ||
                                            shadowMaps.directionalExtent.width != desiredShadowResolution ||
                                            shadowMaps.directionalExtent.height != desiredShadowResolution;
        if (bShadowResolutionDirty) {
            requestShadowResourceRefresh();
        }
    }

    (void)shadowedPointLightBudget;
    (void)shadowSettings;
    (void)desiredShadowResolution;
    syncShadowSettings();
}

ShadowPreparedView DeferredRenderPipeline::prepareShadowPass(const RenderPipelineFrameContext& frame,
                                                             RenderStageContext&               stageCtx)
{
    const auto shadowSettings = currentShadowSettings();
    if (_shadowStage && shadowSettings.isEnabled()) {
        _shadowStage->applySettings(shadowSettings);
        YA_PERF_SCOPE(perf::sample::deferredShadow(), perf::metric::cpuTimeMs(), perf::domain::render());
        if (!frame.submission || !frame.submission->isRecording()) {
            YA_CORE_ERROR("Deferred shadow pass requires a recording submission");
            return {};
        }

        RenderViewRecordingContext view = frame.view;
            if (view.viewExtent.width == 0 && view.viewExtent.height == 0) {
            view.viewExtent = stageCtx.viewExtent;
        }
        return _shadowStage->prepareView(*frame.submission, view);
    }

    PerfState::get().clearMetric(perf::sample::deferredShadow(), perf::metric::cpuTimeMs());
    return {};
}

bool DeferredRenderPipeline::buildViewGraph(RenderGraph& graph,
                                            const RenderPipelineFrameContext& frame,
                                            RenderStageContext& stageCtx,
                                            const ShadowPreparedView& shadowPrepared,
                                            uint32_t vpW,
                                            uint32_t vpH,
                                            ViewOverlayStage::FrameInputs& overlayInputs,
                                            EnvironmentLightingSceneResources& environmentLighting,
                                            DescriptorSetHandle environmentLightingDS,
                                            FrameContext& postContext,
                                            DeferredFrameGraphResources& graphResources,
                                            const ViewTargetLease& targets,
                                            std::optional<RGPassHandle> familyPredecessor)
{
    auto* frameResources = _resourceContext.frameResources();
    YA_CORE_ASSERT(frameResources != nullptr, "Deferred pipeline frame resources are not initialized");
    if (!frame.submission || !frame.submission->isRecording()) {
        return false;
    }
    FrameRecording& submission = *frame.submission;

    RenderViewRecordingContext view = frame.view;
    if (view.viewExtent.width == 0 && view.viewExtent.height == 0) {
        view.viewExtent = stageCtx.viewExtent;
    }

    const bool bUseSSAO = _bEnableSSAO && _ssaoStage;
    DeferredFrameResourceSet::SSAOFrameData   ssaoStorage{};
    DeferredFrameResourceSet::SkyboxFrameData skyboxStorage;
    const DeferredFrameResourceSet::SSAOFrameData*   ssao   = nullptr;
    const DeferredFrameResourceSet::SkyboxFrameData* skybox = nullptr;
    if (bUseSSAO) {
        ssaoStorage = _ssaoStage->buildFrameData(stageCtx);
        ssao        = &ssaoStorage;
    }
    if (_overlayStage) {
        skyboxStorage = _overlayStage->buildSkyboxFrameData(stageCtx);
        skybox        = &skyboxStorage;
    }

    _litPayloads = {};
    if (stageCtx.frameData) {
        _litPasses.beginFrame();
        _unlitPass.beginFrame();
        _litPasses.prepare(stageCtx, _litPayloads);
        _unlitPass.prepare(stageCtx, _litPayloads.unlitFrame);
    }
    const auto* viewBinding = frameResources->beginView(
        submission, view, ssao, skybox, stageCtx.camera, stageCtx.frameData ? &_litPayloads : nullptr);
    if (!viewBinding) {
        return false;
    }
    auto* viewResources = frameResources->mutableViewResources(submission.flightSlot(), view.viewSlot);
    if (!viewResources) {
        return false;
    }
    const uint32_t alignment = std::max(_render ? _render->getUniformBufferOffsetAlignment() : 1u, 1u);
    allocateDeferredViewPassResources(
        submission,
        _render,
        alignment,
        view.frameData,
        _ssaoStage.get(),
        _lightStage.get(),
        &_entityIdPass,
        &_debugNormalPass,
        _overlayStage.get(),
        _spriteStage.get(),
        &_postProcessStage,
        &overlayInputs,
        *viewResources);

    overlayInputs.skybox.frameDescriptorSet = viewBinding->skyboxFrameDescriptorSet;
    _gBufferStage->prepare(stageCtx);

    postContext = FrameContext{
        .view           = frame.view.frameData->view,
        .projection     = frame.view.frameData->projection,
        .viewProjection = frame.view.frameData->viewProjection,
        .cameraPos      = frame.view.frameData->cameraPos,
        .extent         = {.width = vpW, .height = vpH},
    };
    graphResources = {};
    RenderTargetSpec viewViewportSpec = _viewRTSpec;
    RenderTargetSpec viewGBufferSpec  = _gBufferRTSpec;
    const Extent2D viewExtent{vpW, vpH};
    if (viewExtent.width > 0 && viewExtent.height > 0) {
        viewViewportSpec.extent = viewExtent;
        viewGBufferSpec.extent  = viewExtent;
    }

    // Build the complete render graph inline
    const uint64_t viewId = frame.view.task ? frame.view.task->desc.viewId : 0;
    // Import labels that do not embed a View id (shadow buffers, per-view frame
    // data) would otherwise collide when a family records more than one View.
    const RGImportScope importScope(graph, viewId);
    const bool bPostprocessOutputIsSRGB = EFormat::isSRGB(POSTPROCESS_COLOR_FORMAT);

    buildImportFrameBuffersPass(graph, *viewBinding, bUseSSAO, graphResources);
    buildCreateAttachmentTexturesPass(graph, targets, viewId, graphResources);
    
    // Use new pass interface
    DeferredPassCommonInputs commonInputs{
        .graph = graph,
        .stageCtx = stageCtx,
        .viewExtent = viewExtent,
        .viewId = viewId,
        .graphResources = graphResources,
    };
    DeferredPassResourceInputs resourceInputs{
        .frameBinding = viewBinding,
        .familyPredecessor = familyPredecessor,
    };
    buildGBufferPass(commonInputs, resourceInputs);

    // Shadow pass must execute before light pass.
    buildShadowPass(graph, stageCtx, shadowPrepared, viewId, graphResources, familyPredecessor);

    if (bUseSSAO) {
        buildSSAOPass(graph, stageCtx, *viewBinding, targets, viewResources, viewId, bUseSSAO, graphResources);
    }
    buildLightPass(graph, stageCtx, *viewBinding, viewResources, &environmentLighting, environmentLightingDS, viewExtent, viewId, graphResources);

    // The fixed point. The lit colour is what a screen-space effect reads, so
    // the walk sits between the light pass and everything drawn on top of it.
    // An enabled effect may replace the colour stream, and the replacement is
    // what the passes below consume.
    if (!_screenSpaceEffects.empty()) {
        graphResources.textures.viewColor =
            applyAfterLightingScreenSpaceEffects(graph, stageCtx, &submission, graphResources, viewId, viewExtent,
                                                  frame.bDebugExportsRequested);
    }

    buildForwardOpaquePass(graph, viewExtent, viewId, graphResources);
    buildSkyboxPass(graph, stageCtx, *viewBinding, &overlayInputs, viewExtent, viewId, graphResources);
    buildSprite2DPass(graph, stageCtx, viewResources, viewExtent, viewId, graphResources);
    // Every 3D writer has landed; resolve the colour stream over time before
    // anything that must stay pixel-exact reads it. Bloom, overlay and
    // postprocess read the resolved stream and are themselves unjittered.
    buildTaaPass(graph, stageCtx, &submission, targets, frame.derivedScene, viewExtent, viewId,
                 frame.bDebugExportsRequested, graphResources);
    // Blend surfaces join the resolved 3D image here, after TAA (depth-less
    // fragments have no motion vectors to reproject) and before the before-bloom
    // effects so fog sees them and bloom integrates them. The overlay stays after
    // bloom, where billboards and gizmos are not bloomed.
    buildTransparentLitPass(graph, stageCtx, *viewBinding, viewResources, environmentLightingDS, viewExtent, viewId, graphResources);
    // Fog reads the resolved 3D image before bloom integrates it.
    if (!_screenSpaceEffects.empty()) {
        graphResources.textures.viewColor = applyBeforeBloomScreenSpaceEffects(
            graph, stageCtx, &submission, graphResources, graphResources.textures.viewColor, viewId, viewExtent);
    }
    // The finished lit image: linear HDR, every lit writer has landed and the
    // before-bloom effects (fog) have run, so this is the frame the probe must
    // measure. Bloom and postprocess are presentation, not the lighting result.
    buildWorldProbePass(graph, stageCtx, viewExtent, viewId,
                        frame.view.task ? frame.view.task->desc.bDisplayRoot : false, graphResources);
    buildBloomPass(graph, targets, viewResources, &postContext, viewExtent, viewId,
                   frame.bDebugExportsRequested, graphResources);
    buildForwardTransparentPass(graph, stageCtx, &overlayInputs, viewResources, viewExtent, viewId, graphResources);
    buildDebugNormalsPass(graph, stageCtx, *viewBinding, viewResources, viewExtent, viewId, graphResources);
    buildEntityIdPass(graph, stageCtx, *viewBinding, viewResources, &overlayInputs, viewExtent, viewId, graphResources);
    buildPostprocessPass(graph, viewResources, &postContext, viewExtent, bPostprocessOutputIsSRGB, viewId, graphResources);

    // Export outputs for downstream consumers (viewport compositor, debug views, picking)
    deferred_frame_graph_passes::exportGraphOutputs(graph,
                                                    graphResources,
                                                    viewId,
                                                    frame.bDebugExportsRequested);

    return true;
}

// ═══════════════════════════════════════════════════════════════════════
// Pass construction implementations
// ═══════════════════════════════════════════════════════════════════════

void DeferredRenderPipeline::buildImportFrameBuffersPass(RenderGraph& graph,
                                                         const DeferredFrameResourceSet::Binding& frameBinding,
                                                         bool bUseSSAO,
                                                         DeferredFrameGraphResources& out)
{
    out.buffers.frame = graph.importBuffer(makeHostWrittenImportedBufferDesc(
        frameBinding.frame.buffer,
        "Deferred.FrameUBO",
        EBufferUsage::UniformBuffer,
        frameBinding.frame.offset,
        frameBinding.frame.size));
    out.buffers.light = graph.importBuffer(makeHostWrittenImportedBufferDesc(
        frameBinding.light.buffer,
        "Deferred.LightUBO",
        EBufferUsage::UniformBuffer,
        frameBinding.light.offset,
        frameBinding.light.size));
    out.buffers.skinning = graph.importBuffer(makeHostWrittenImportedBufferDesc(
        frameBinding.skinningBuffer,
        "Deferred.SkinningSSBO",
        EBufferUsage::StorageBuffer));
    if (bUseSSAO) {
        out.buffers.ssaoFrame = graph.importBuffer(makeHostWrittenImportedBufferDesc(
            frameBinding.ssaoFrame.buffer,
            "Deferred.SSAOFrameUBO",
            EBufferUsage::UniformBuffer,
            frameBinding.ssaoFrame.offset,
            frameBinding.ssaoFrame.size));
    }
    out.buffers.skyboxFrame = graph.importBuffer(makeHostWrittenImportedBufferDesc(
        frameBinding.skyboxFrame.buffer,
        "Deferred.SkyboxFrameUBO",
        EBufferUsage::UniformBuffer,
        frameBinding.skyboxFrame.offset,
        frameBinding.skyboxFrame.size));
}

void DeferredRenderPipeline::buildCreateAttachmentTexturesPass(RenderGraph& graph,
                                                               const ViewTargetLease& targets,
                                                               uint64_t viewId,
                                                               DeferredFrameGraphResources& out)
{
    (void)viewId;
    const auto importTarget = [&](EViewAttachment role, std::string_view label, EImageLayout::T finalLayout, EImageUsage::T usage) {
        auto target = targets.find(role);
        YA_CORE_ASSERT(target != nullptr, "Deferred View target is missing role {}", static_cast<uint32_t>(role));
        return graph.importTexture(makeImportedTextureDesc(target, label, finalLayout, usage));
    };

    for (uint32_t attachmentIndex = 0; attachmentIndex < out.textures.gBufferColors.size(); ++attachmentIndex) {
        const auto label = std::format("DeferredGBuffer.Color{}", attachmentIndex);
        out.textures.gBufferColors[attachmentIndex] = importTarget(
            static_cast<EViewAttachment>(static_cast<uint8_t>(EViewAttachment::GBuffer0) + attachmentIndex),
            label, EImageLayout::ShaderReadOnlyOptimal, _gBufferRTSpec.attachments.colorAttach[attachmentIndex].usage);
    }
    YA_CORE_ASSERT(_gBufferRTSpec.attachments.depthAttach.has_value(),
                   "Deferred GBuffer graph requires a depth attachment spec");
    out.textures.gBufferDepth = importTarget(
        EViewAttachment::SceneDepth, "DeferredGBuffer.Depth", EImageLayout::ShaderReadOnlyOptimal,
        _gBufferRTSpec.attachments.depthAttach->usage);

    YA_CORE_ASSERT(!_viewRTSpec.attachments.colorAttach.empty(),
                   "Deferred viewport graph requires a color attachment spec");
    out.textures.viewColor = importTarget(
        EViewAttachment::SceneColor, "DeferredView.Color", EImageLayout::ShaderReadOnlyOptimal,
        _viewRTSpec.attachments.colorAttach.front().usage);

    AttachmentDescription entityIdDesc{};
    entityIdDesc.format      = EFormat::R32_UINT;
    entityIdDesc.samples     = ESampleCount::Sample_1;
    entityIdDesc.loadOp      = EAttachmentLoadOp::Clear;
    entityIdDesc.storeOp     = EAttachmentStoreOp::Store;
    entityIdDesc.usage       = EImageUsage::ColorAttachment | EImageUsage::TransferSrc;
    entityIdDesc.finalLayout = EImageLayout::ColorAttachmentOptimal;
    out.textures.entityId = importTarget(
        EViewAttachment::EntityId, "DeferredView.EntityId", EImageLayout::ColorAttachmentOptimal, entityIdDesc.usage);
    out.textures.postprocessOutput = importTarget(
        EViewAttachment::DisplayColor, "DeferredView.Display", EImageLayout::ShaderReadOnlyOptimal,
        EImageUsage::ColorAttachment | EImageUsage::Sampled | EImageUsage::TransferSrc);
}

DeferredPassOutputs DeferredRenderPipeline::buildGBufferPass(
    const DeferredPassCommonInputs& common,
    const DeferredPassResourceInputs& resources)
{
    YA_CORE_ASSERT(resources.frameBinding, "GBuffer pass requires frameBinding");
    
    constexpr std::string_view kTopologyPassGBuffer = "Deferred GBuffer";
    // The raster area is the View's own extent. The pipeline-level spec extent is
    // only the creation-time placeholder (buildCreateAttachmentTexturesPass
    // overrides it per View), so taking it here rasterizes the whole world into
    // that smaller rect whenever a View differs from it -- which the editor's
    // authoring panel, at its own device-pixel size, always does.
    const auto& gbufferExtent = common.viewExtent;

    DeferredGBufferPassParams params{
        .frame = {
            .handle = common.graphResources.buffers.frame,
            .range  = RGBufferRange{
                .offset = resources.frameBinding->frame.offset,
                .size   = resources.frameBinding->frame.size
            },
        },
        .light = {
            .handle = common.graphResources.buffers.light,
            .range  = RGBufferRange{
                .offset = resources.frameBinding->light.offset,
                .size   = resources.frameBinding->light.size
            },
        },
        .skinning                    = common.graphResources.buffers.skinning,
        .gBufferColors               = common.graphResources.textures.gBufferColors,
        .gBufferDepth                = common.graphResources.textures.gBufferDepth,
        .renderArea                  = Rect2D{.pos = {0, 0}, .extent = gbufferExtent.toVec2()},
        .layerCount                  = 1,
        .frameAndLightDescriptorSet  = resources.frameBinding->frameAndLightDescriptorSet,
        .skinningDescriptorSet       = resources.frameBinding->skinningDescriptorSet,
    };

    RGPassHandle passHandle = common.graph.addPass(
        makeViewGraphName(kTopologyPassGBuffer, common.viewId),
        [&params, predecessor = resources.familyPredecessor](RGPassBuilder& passBuilder) {
            if (predecessor.has_value()) {
                passBuilder.dependsOn(*predecessor);
            }
            passBuilder.uniformRead(params.frame.handle, params.frame.range);
            passBuilder.uniformRead(params.light.handle, params.light.range);
            passBuilder.storageRead(params.skinning);
            passBuilder.declareRaster({
                .renderArea = params.renderArea,
                .layerCount = params.layerCount,
                .colors = {
                    {.color = params.gBufferColors[0], .clearValue = ClearValue(0.0f, 0.0f, 0.0f, 1.0f), .loadOp = EAttachmentLoadOp::Clear, .storeOp = EAttachmentStoreOp::Store, .finalLayout = EImageLayout::ShaderReadOnlyOptimal},
                    {.color = params.gBufferColors[1], .clearValue = ClearValue(0.0f, 0.0f, 0.0f, 1.0f), .loadOp = EAttachmentLoadOp::Clear, .storeOp = EAttachmentStoreOp::Store, .finalLayout = EImageLayout::ShaderReadOnlyOptimal},
                    {.color = params.gBufferColors[2], .clearValue = ClearValue(0.0f, 0.0f, 0.0f, 0.0f), .loadOp = EAttachmentLoadOp::Clear, .storeOp = EAttachmentStoreOp::Store, .finalLayout = EImageLayout::ShaderReadOnlyOptimal},
                    {.color = params.gBufferColors[3], .clearValue = ClearValue(0.0f, 0.0f, 0.0f, 0.0f), .loadOp = EAttachmentLoadOp::Clear, .storeOp = EAttachmentStoreOp::Store, .finalLayout = EImageLayout::ShaderReadOnlyOptimal},
                },
                .depth = RGDepthAttachmentDesc{
                    .depth       = params.gBufferDepth,
                    .clearValue  = ClearValue(1.0f, 0),
                    .loadOp      = EAttachmentLoadOp::Clear,
                    .storeOp     = EAttachmentStoreOp::Store,
                    .finalLayout = EImageLayout::ShaderReadOnlyOptimal,
                },
            });
        },
        [stageCtx = common.stageCtx, params, gBufferStage = _gBufferStage.get()](RGRenderContext& rgCtx) {
            const auto rasterParams = rgCtx.getRasterPassExecutionParams();
            [[maybe_unused]] IBuffer* const frameBuffer    = rgCtx.resolveBuffer(params.frame.handle);
            [[maybe_unused]] IBuffer* const lightBuffer    = rgCtx.resolveBuffer(params.light.handle);
            [[maybe_unused]] IBuffer* const skinningBuffer = rgCtx.resolveBuffer(params.skinning);

            rgCtx.beginDeclaredRasterRendering();

            const auto gbufferExtent = rasterParams.getRenderExtent();
            const auto vpW           = gbufferExtent.width;
            const auto vpH           = gbufferExtent.height;
            setSceneViewport(rgCtx.getCommandBuffer(), vpW, vpH);

            gBufferStage->execute(stageCtx, GBufferStage::FrameInputs{
                .frameAndLightDescriptorSet = params.frameAndLightDescriptorSet,
                .skinningDescriptorSet      = params.skinningDescriptorSet,
            });
            rgCtx.endRendering();
        });
    
    common.graphResources.passes.gBuffer = passHandle;
    return DeferredPassOutputs{.passHandle = passHandle};
}

// ═══════════════════════════════════════════════════════════════════════
// Depth Copy
// ═══════════════════════════════════════════════════════════════════════

// ═══════════════════════════════════════════════════════════════════════
// Viewport Pass
// ═══════════════════════════════════════════════════════════════════════

RGTextureHandle DeferredRenderPipeline::applyAfterLightingScreenSpaceEffects(
    RenderGraph& graph,
    const RenderStageContext& stageCtx,
    FrameRecording* submission,
    const DeferredFrameGraphResources& graphResources,
    uint64_t viewId,
    Extent2D viewExtent,
    bool bExportDebugTargets)
{
    ScreenSpaceEffectContext ctx{
        .graph       = graph,
        .stageCtx    = stageCtx,
        .submission  = submission,
        .viewId      = viewId,
        .viewExtent  = viewExtent,
        .color       = graphResources.textures.viewColor,
        .depth       = graphResources.textures.gBufferDepth,
        .normals     = graphResources.textures.gBufferColors[1],
        .surface     = graphResources.textures.gBufferColors[0],
        // The GBuffer pass rasterizes through the engine's flipped viewport, so
        // the attachments are "y up" and an effect converting uv to clip space
        // has to flip. This is the pipeline's fact, not the effect's setting.
        // This View's frame input: an effect that produces a look-at-able image
        // publishes it only when this View asked.
        .bExportDebugTargets = bExportDebugTargets,
    };
    return _screenSpaceEffects.applyAfterLighting(ctx, graphResources.textures.viewColor);
}

RGTextureHandle DeferredRenderPipeline::applyBeforeBloomScreenSpaceEffects(
    RenderGraph& graph,
    const RenderStageContext& stageCtx,
    FrameRecording* submission,
    const DeferredFrameGraphResources& graphResources,
    RGTextureHandle colorStream,
    uint64_t viewId,
    Extent2D viewExtent)
{
    // The finished 3D image: opaque geometry has landed, but bloom and the
    // tonemap have not seen it yet. Everything an effect here returns becomes
    // bloom's input.
    ScreenSpaceEffectContext ctx{
        .graph       = graph,
        .stageCtx    = stageCtx,
        .submission  = submission,
        .viewId      = viewId,
        .viewExtent  = viewExtent,
        .color       = colorStream,
        .depth       = graphResources.textures.gBufferDepth,
        // No normals/surface here: the point is "the finished image", and an
        // effect that needs the G-buffer belongs at AfterLighting instead.
        .normals     = RGTextureHandle{},
        .surface     = RGTextureHandle{},
        // Depth comes from the same GBuffer attachment SSR reconstructs from,
        // so it follows that pass's viewport convention.
    };
    return _screenSpaceEffects.applyBeforeBloom(ctx, colorStream);
}

void DeferredRenderPipeline::buildSSAOPass(RenderGraph& graph,
                                           const RenderStageContext& stageCtx,
                                           const DeferredFrameResourceSet::Binding& frameBinding,
                                           const ViewTargetLease& targets,
                                           const DeferredFrameResourceSet::ViewResources* viewResources,
                                           uint64_t viewId,
                                           bool bUseSSAO,
                                           DeferredFrameGraphResources& graphResources)
{
    if (!bUseSSAO) {
        return;
    }

    auto ssaoTarget = targets.find(EViewAttachment::SSAO);
    YA_CORE_ASSERT(ssaoTarget != nullptr, "Deferred SSAO requires a prepared target");
    const auto ssaoOutput = graph.importTexture(makeImportedTextureDesc(
        *ssaoTarget, "Deferred.SSAO", EImageLayout::ShaderReadOnlyOptimal,
        EImageUsage::ColorAttachment | EImageUsage::Sampled));
    graphResources.textures.ssao = _ssaoStage->appendGraphPass(
        graph,
        stageCtx,
        DeferredSSAOPassParams{
            .frame              = *graphResources.buffers.ssaoFrame,
            .frameRange         = RGBufferRange{.offset = frameBinding.ssaoFrame.offset, .size = frameBinding.ssaoFrame.size},
            .albedo             = graphResources.textures.gBufferColors[0],
            .normal             = graphResources.textures.gBufferColors[1],
            .depth              = graphResources.textures.gBufferDepth,
            .frameDescriptorSet = frameBinding.ssaoFrameDescriptorSet,
            .inputDescriptorSet = viewResources ? viewResources->ssao.inputs.set : DescriptorSetHandle{},
            .viewId             = viewId,
        },
        ssaoOutput);
}

void DeferredRenderPipeline::buildLightPass(RenderGraph& graph,
                                            const RenderStageContext& stageCtx,
                                            const DeferredFrameResourceSet::Binding& frameBinding,
                                            const DeferredFrameResourceSet::ViewResources* viewResources,
                                            const EnvironmentLightingSceneResources* environmentLighting,
                                            DescriptorSetHandle environmentLightingDS,
                                            Extent2D viewExtent,
                                            uint64_t viewId,
                                            DeferredFrameGraphResources& graphResources)
{
    constexpr std::string_view kTopologyPassLight = "Deferred Light";

    if (environmentLighting && environmentLighting->isComplete()) {
        graphResources.textures.environmentCubemap = graph.importTexture(
            makeImportedTextureDesc(environmentLighting->cubemap,
                                    "DeferredLight.Environment.Cubemap",
                                    EImageLayout::ShaderReadOnlyOptimal));
        graphResources.textures.environmentIrradiance = graph.importTexture(
            makeImportedTextureDesc(environmentLighting->irradiance,
                                    "DeferredLight.Environment.Irradiance",
                                    EImageLayout::ShaderReadOnlyOptimal));
        graphResources.textures.environmentPrefilter = graph.importTexture(
            makeImportedTextureDesc(environmentLighting->prefilter,
                                    "DeferredLight.Environment.Prefilter",
                                    EImageLayout::ShaderReadOnlyOptimal));
        graphResources.textures.environmentBrdfLut = graph.importTexture(
            makeImportedTextureDesc(environmentLighting->brdfLut,
                                    "DeferredLight.Environment.BrdfLut",
                                    EImageLayout::ShaderReadOnlyOptimal));
    }

    graphResources.textures.shadowDepth = graphResources.passes.shadow.shadowDepth;
    graphResources.textures.pointShadow = graphResources.passes.shadow.pointShadow;
    graphResources.textures.spotShadow  = graphResources.passes.shadow.spotShadow;

    DeferredLightPassParams params{
        .frame = {
            .handle = graphResources.buffers.frame,
            .range  = RGBufferRange{.offset = frameBinding.frame.offset, .size = frameBinding.frame.size},
        },
        .light = {
            .handle = graphResources.buffers.light,
            .range  = RGBufferRange{.offset = frameBinding.light.offset, .size = frameBinding.light.size},
        },
        .gBufferColors                    = graphResources.textures.gBufferColors,
        .gBufferDepth                     = graphResources.textures.gBufferDepth,
        .ssao                             = graphResources.textures.ssao,
        .environmentCubemap               = graphResources.textures.environmentCubemap,
        .environmentIrradiance            = graphResources.textures.environmentIrradiance,
        .environmentPrefilter             = graphResources.textures.environmentPrefilter,
        .environmentBrdfLut               = graphResources.textures.environmentBrdfLut,
        .shadowDepth                      = graphResources.textures.shadowDepth,
        .pointShadow                      = graphResources.textures.pointShadow,
        .spotShadow                       = graphResources.textures.spotShadow,
        .viewColor                    = graphResources.textures.viewColor,
        .renderArea                      = Rect2D{.pos = {0, 0}, .extent = viewExtent.toVec2()},
        .layerCount                      = 1,
        .frameAndLightDescriptorSet      = frameBinding.frameAndLightDescriptorSet,
        .environmentLightingDescriptorSet = environmentLightingDS,
        .gBufferTextureDescriptorSet     = viewResources ? viewResources->lighting.gBufferTextures.set : DescriptorSetHandle{},
        .shadowDescriptorSet             = viewResources ? viewResources->lighting.shadows.set : DescriptorSetHandle{},
    };

    graphResources.passes.light = graph.addPass(
        makeViewGraphName(kTopologyPassLight, viewId),
        [&params](RGPassBuilder& passBuilder) {
            passBuilder.uniformRead(params.frame.handle, params.frame.range);
            passBuilder.uniformRead(params.light.handle, params.light.range);
            for (const auto handle : params.gBufferColors) {
                passBuilder.read(handle);
            }
            passBuilder.read(params.gBufferDepth);
            if (params.ssao.has_value()) {
                passBuilder.read(*params.ssao);
            }
            if (params.shadowDepth.has_value()) {
                passBuilder.read(*params.shadowDepth);
            }
            if (params.pointShadow.has_value()) {
                passBuilder.read(*params.pointShadow);
            }
            if (params.spotShadow.has_value()) {
                passBuilder.read(*params.spotShadow);
            }
            if (params.environmentCubemap.has_value()) {
                passBuilder.read(*params.environmentCubemap);
            }
            if (params.environmentIrradiance.has_value()) {
                passBuilder.read(*params.environmentIrradiance);
            }
            if (params.environmentPrefilter.has_value()) {
                passBuilder.read(*params.environmentPrefilter);
            }
            if (params.environmentBrdfLut.has_value()) {
                passBuilder.read(*params.environmentBrdfLut);
            }
            passBuilder.declareRaster({
                .renderArea = params.renderArea,
                .layerCount = params.layerCount,
                .colors = {{
                    .color       = params.viewColor,
                    .clearValue  = ClearValue(0.0f, 0.0f, 0.0f, 0.0f),
                    .loadOp      = EAttachmentLoadOp::Clear,
                    .storeOp     = EAttachmentStoreOp::Store,
                    .finalLayout = EImageLayout::ShaderReadOnlyOptimal,
                }},
            });
        },
        [stageCtx, params, lightStage = _lightStage.get()](RGRenderContext& rgCtx) {
            [[maybe_unused]] const auto rasterParams = rgCtx.getRasterPassExecutionParams();
            lightStage->writeGBufferTextureDescriptors(
                params.gBufferTextureDescriptorSet,
                rgCtx.getBindingContext(),
                params.gBufferColors[0],
                params.gBufferColors[1],
                params.gBufferColors[2],
                params.gBufferColors[3],
                params.gBufferDepth,
                params.ssao);

            rgCtx.beginDeclaredRasterRendering();
            YA_PERF_SCOPE(perf::sample::deferredLight(), perf::metric::cpuTimeMs(), perf::domain::render());
            lightStage->execute(
                stageCtx,
                params.frameAndLightDescriptorSet,
                params.environmentLightingDescriptorSet,
                params.gBufferTextureDescriptorSet,
                params.shadowDescriptorSet);
            rgCtx.endRendering();
        });
}

void DeferredRenderPipeline::buildShadowPass(RenderGraph& graph,
                                             const RenderStageContext& stageCtx,
                                             const ShadowPreparedView& shadowPrepared,
                                             uint64_t viewId,
                                             DeferredFrameGraphResources& graphResources,
                                             std::optional<RGPassHandle> dependency)
{
    if (!_shadowStage || !shadowPrepared.valid()) {
        return;
    }

    graphResources.passes.shadow = _shadowStage->appendGraphPasses(
        graph,
        stageCtx,
        shadowPrepared,
        dependency);
}

void DeferredRenderPipeline::buildForwardOpaquePass(RenderGraph& graph,
                                                    Extent2D viewExtent,
                                                    uint64_t viewId,
                                                    DeferredFrameGraphResources& graphResources)
{
    constexpr std::string_view kTopologyPassForwardOpaque = "Deferred Forward Opaque";
    DeferredForwardOpaquePassParams params{
        .color      = graphResources.textures.viewColor,
        .depth      = graphResources.textures.gBufferDepth,
        .renderArea = {.pos = {0, 0}, .extent = viewExtent.toVec2()},
        .layerCount = 1,
    };

    (void)graph.addPass(
        makeViewGraphName(kTopologyPassForwardOpaque, viewId),
        [&params](RGPassBuilder& passBuilder) {
            passBuilder.declareRaster({
                .renderArea = params.renderArea,
                .layerCount = params.layerCount,
                .colors = {{
                    .color       = params.color,
                    .loadOp      = EAttachmentLoadOp::Load,
                    .storeOp     = EAttachmentStoreOp::Store,
                    .finalLayout = EImageLayout::ShaderReadOnlyOptimal,
                }},
                .depth = RGDepthAttachmentDesc{
                    .depth       = params.depth,
                    .loadOp      = EAttachmentLoadOp::Load,
                    .storeOp     = EAttachmentStoreOp::Store,
                    .finalLayout = EImageLayout::ShaderReadOnlyOptimal,
                },
            });
        },
        [](RGRenderContext& rgCtx) {
            rgCtx.beginDeclaredRasterRendering();
            rgCtx.endRendering();
        });
}

void DeferredRenderPipeline::buildSkyboxPass(RenderGraph& graph,
                                             const RenderStageContext& stageCtx,
                                             const DeferredFrameResourceSet::Binding& frameBinding,
                                             const ViewOverlayStage::FrameInputs* overlayInputs,
                                             Extent2D viewExtent,
                                             uint64_t viewId,
                                             DeferredFrameGraphResources& graphResources)
{
    constexpr std::string_view kTopologyPassSkybox = "Deferred Skybox";
    DeferredSkyboxPassParams params{
        .frame = {
            .handle = graphResources.buffers.skyboxFrame,
            .range  = RGBufferRange{
                .offset = frameBinding.skyboxFrame.offset,
                .size   = frameBinding.skyboxFrame.size,
            },
        },
        .viewColor = graphResources.textures.viewColor,
        .depth         = graphResources.textures.gBufferDepth,
        .renderArea    = {.pos = {0, 0}, .extent = viewExtent.toVec2()},
        .layerCount    = 1,
        .skybox        = overlayInputs
            ? overlayInputs->skybox
            : ViewOverlayStage::FrameInputs::SkyboxInput{},
    };

    graphResources.passes.skybox = graph.addPass(
        makeViewGraphName(kTopologyPassSkybox, viewId),
        [&params](RGPassBuilder& passBuilder) {
            passBuilder.uniformRead(params.frame.handle, params.frame.range);
            passBuilder.declareRaster({
                .renderArea = params.renderArea,
                .layerCount = params.layerCount,
                .colors = {{
                    .color       = params.viewColor,
                    .loadOp      = EAttachmentLoadOp::Load,
                    .storeOp     = EAttachmentStoreOp::Store,
                    .finalLayout = EImageLayout::ShaderReadOnlyOptimal,
                }},
                .depth = RGDepthAttachmentDesc{
                    .depth       = params.depth,
                    .loadOp      = EAttachmentLoadOp::Load,
                    .storeOp     = EAttachmentStoreOp::Store,
                    .finalLayout = EImageLayout::ShaderReadOnlyOptimal,
                },
            });
        },
        [stageCtx, params, overlayStage = _overlayStage.get()](RGRenderContext& rgCtx) {
            [[maybe_unused]] const auto rasterParams = rgCtx.getRasterPassExecutionParams();
            rgCtx.beginDeclaredRasterRendering();
            overlayStage->executeSkybox(stageCtx, params.skybox);
            rgCtx.endRendering();
        });
}

void DeferredRenderPipeline::buildSprite2DPass(RenderGraph& graph,
                                               const RenderStageContext& stageCtx,
                                               const DeferredFrameResourceSet::ViewResources* viewResources,
                                               Extent2D viewExtent,
                                               uint64_t viewId,
                                               DeferredFrameGraphResources& graphResources)
{
    constexpr std::string_view kTopologyPassSprites = "Deferred Sprites";
    if (!_spriteStage) {
        return;
    }

    const ViewRenderData* frameData = stageCtx.frameData;
    if (!frameData || frameData->worldSprites.empty()) {
        return;
    }

    DeferredSprite2DPassParams params{
        .color      = graphResources.textures.viewColor,
        .depth      = graphResources.textures.gBufferDepth,
        .renderArea = {.pos = {0, 0}, .extent = viewExtent.toVec2()},
        .layerCount = 1,
        .bindings   = viewResources ? viewResources->sprite : Sprite2DPassBindings{},
    };

    (void)graph.addPass(
        makeViewGraphName(kTopologyPassSprites, viewId),
        [&params](RGPassBuilder& passBuilder) {
            passBuilder.declareRaster({
                .renderArea = params.renderArea,
                .layerCount = params.layerCount,
                .colors = {{
                    .color       = params.color,
                    .loadOp      = EAttachmentLoadOp::Load,
                    .storeOp     = EAttachmentStoreOp::Store,
                    .finalLayout = EImageLayout::ShaderReadOnlyOptimal,
                }},
                .depth = RGDepthAttachmentDesc{
                    .depth       = params.depth,
                    .loadOp      = EAttachmentLoadOp::Load,
                    .storeOp     = EAttachmentStoreOp::Store,
                    .finalLayout = EImageLayout::ShaderReadOnlyOptimal,
                    .bReadOnly   = true,
                },
            });
        },
        [stageCtx, params, spriteStage = _spriteStage.get()](RGRenderContext& rgCtx) {
            [[maybe_unused]] const auto rasterParams = rgCtx.getRasterPassExecutionParams();
            rgCtx.beginDeclaredRasterRendering();
            spriteStage->executeSprites(stageCtx, params.bindings);
            rgCtx.endRendering();
        });
}

void DeferredRenderPipeline::buildTaaPass(RenderGraph& graph,
                                          const RenderStageContext& stageCtx,
                                          FrameRecording* submission,
                                          const ViewTargetLease& targets,
                                          const Scene* scene,
                                          Extent2D viewExtent,
                                          uint64_t viewId,
                                          bool bExportDebugTargets,
                                          DeferredFrameGraphResources& graphResources)
{
    if (!_taaStage || !_taaStage->isEnabled() || submission == nullptr)
    {
        return;
    }

    TaaPassContext ctx{
        .graph       = graph,
        .stageCtx    = stageCtx,
        .submission  = submission,
        .viewId      = viewId,
        // The View's target identity: a resize, a format change or a pipeline
        // switch replaces the allocation, and the history must not survive it.
        .targetGeneration = targets ? targets.allocation->generation : 0,
        .scene       = scene,
        .viewExtent  = viewExtent,
        // This frame's 3D colour stream: the lit colour after the opaque, skybox,
        // sprite and transparent segments joined it.
        .color       = graphResources.textures.viewColor,
        .depth       = graphResources.textures.gBufferDepth,
        // The GBuffer pass rasterizes through the engine's flipped viewport, so
        // the attachments are "y up" and a pass converting uv to clip space has
        // to flip. This is the pipeline's fact, not the effect's setting.
        // TAA's two debug views (history weight, reprojection velocity) are graph
        // transients too: this View publishes them only on the frames it asked.
        .bExportDebugTargets = bExportDebugTargets,
    };

    RGTextureHandle resolved = ctx.color;
    if (!_taaStage->appendGraphPass(ctx, resolved))
    {
        // The jitter was already applied to this View's camera (see
        // beginViewRecording), so a missing resolve is a visibly wrong frame, not
        // a quiet fallback. Name it once.
        static bool bReportedMissingResolve = false;
        if (!bReportedMissingResolve)
        {
            bReportedMissingResolve = true;
            YA_CORE_ERROR("[TAA] resolve pass could not be appended for view {}; the view is jittered "
                          "without a resolve",
                          viewId);
        }
        return;
    }

    // The published View colour is the resolved one: the compositor, the
    // inspector and anything reading "what the frame shows" gets the image the
    // display gets, not the jittered render target behind it.
    graphResources.textures.viewColor = resolved;
}

void DeferredRenderPipeline::buildWorldProbePass(RenderGraph&                 graph,
                                                const RenderStageContext&    stageCtx,
                                                Extent2D                     viewExtent,
                                                uint64_t                     viewId,
                                                bool                         bIsDisplayRoot,
                                                DeferredFrameGraphResources& graphResources)
{
    if (!_worldProbe) {
        return;
    }
    _worldProbe->appendGraphPass(graph,
                                 stageCtx.camera.view,
                                 stageCtx.camera.projection,
                                 bIsDisplayRoot,
                                 graphResources.textures.gBufferDepth,
                                 graphResources.textures.viewColor,
                                 viewExtent,
                                 viewId);
}

void DeferredRenderPipeline::buildBloomPass(RenderGraph& graph,
                                            const ViewTargetLease& targets,
                                            const DeferredFrameResourceSet::ViewResources* viewResources,
                                            FrameContext* postContext,
                                            Extent2D viewExtent,
                                            uint64_t viewId,
                                            bool bExportDebugTargets,
                                            DeferredFrameGraphResources& graphResources)
{
    const auto importBloom = [&](EViewAttachment role, std::string_view label) {
        auto target = targets.find(role);
        return target
            ? graph.importTexture(makeImportedTextureDesc(
                  *target, label, EImageLayout::ShaderReadOnlyOptimal,
                  EImageUsage::ColorAttachment | EImageUsage::Sampled))
            : RGTextureHandle{};
    };
    const auto bloomComposite = _postProcessStage.appendBloomGraphPasses(
        graph,
        graphResources.textures.viewColor,
        viewExtent,
        postContext,
        viewId,
        viewResources ? viewResources->post.bloom : BloomPassBindings{},
        importBloom(EViewAttachment::BloomExtract, "Deferred.BloomExtract"),
        importBloom(EViewAttachment::BloomBlur, "Deferred.BloomBlur"),
        importBloom(EViewAttachment::BloomComposite, "Deferred.BloomComposite"),
        bExportDebugTargets);
    if (bloomComposite.isValid()) {
        graphResources.textures.bloomComposite = bloomComposite;
    }
    graphResources.textures.overlayInput = bloomComposite.isValid()
        ? bloomComposite
        : graphResources.textures.viewColor;
}

void DeferredRenderPipeline::buildForwardTransparentPass(RenderGraph& graph,
                                                         const RenderStageContext& stageCtx,
                                                         const ViewOverlayStage::FrameInputs* overlayInputs,
                                                         const DeferredFrameResourceSet::ViewResources* viewResources,
                                                         Extent2D viewExtent,
                                                         uint64_t viewId,
                                                         DeferredFrameGraphResources& graphResources)
{
    constexpr std::string_view kTopologyPassForwardTransparent = "Deferred Forward Transparent";
    DeferredForwardTransparentPassParams params{
        .color      = graphResources.textures.overlayInput,
        .depth      = graphResources.textures.gBufferDepth,
        .renderArea = {.pos = {0, 0}, .extent = viewExtent.toVec2()},
        .layerCount = 1,
        .overlay    = overlayInputs
            ? *overlayInputs
            : ViewOverlayStage::FrameInputs{},
        .overlayBindings = viewResources ? viewResources->overlay : OverlayPassBindings{},
    };

    graphResources.passes.sceneOverlay = graph.addPass(
        makeViewGraphName(kTopologyPassForwardTransparent, viewId),
        [&params](RGPassBuilder& passBuilder) {
            passBuilder.declareRaster({
                .renderArea = params.renderArea,
                .layerCount = params.layerCount,
                .colors = {{
                    .color       = params.color,
                    .loadOp      = EAttachmentLoadOp::Load,
                    .storeOp     = EAttachmentStoreOp::Store,
                    .finalLayout = EImageLayout::ShaderReadOnlyOptimal,
                }},
                .depth = RGDepthAttachmentDesc{
                    .depth       = params.depth,
                    .loadOp      = EAttachmentLoadOp::Load,
                    .storeOp     = EAttachmentStoreOp::Store,
                    .finalLayout = EImageLayout::ShaderReadOnlyOptimal,
                },
            });
        },
        [stageCtx, params, overlayStage = _overlayStage.get()](RGRenderContext& rgCtx) {
            [[maybe_unused]] const auto rasterParams = rgCtx.getRasterPassExecutionParams();
            rgCtx.beginDeclaredRasterRendering();
            YA_PERF_SCOPE(perf::sample::deferredOverlay(), perf::metric::cpuTimeMs(), perf::domain::render());
            overlayStage->executeOverlay(stageCtx, params.overlay, params.overlayBindings);
            rgCtx.endRendering();
        });
}

void DeferredRenderPipeline::buildTransparentLitPass(RenderGraph& graph,
                                                      const RenderStageContext& stageCtx,
                                                      const DeferredFrameResourceSet::Binding& frameBinding,
                                                      const DeferredFrameResourceSet::ViewResources* viewResources,
                                                      DescriptorSetHandle environmentLightingDS,
                                                      Extent2D viewExtent,
                                                      uint64_t viewId,
                                                      DeferredFrameGraphResources& graphResources)
{
    if (!_bLitPassesReady || !stageCtx.frameData) {
        return;
    }
    if (!frameBinding.pbrFrameDescriptorSet || !frameBinding.phongFrameDescriptorSet ||
        !frameBinding.unlitFrameDescriptorSet) {
        return;
    }

    constexpr std::string_view kTopologyPassTransparentLit = "Deferred Transparent 3D";
    const auto  color    = graphResources.textures.viewColor;
    const auto  depth    = graphResources.textures.gBufferDepth;
    const auto  shadowDS = viewResources ? viewResources->lighting.shadows.set : DescriptorSetHandle{};
    const auto  skyboxDS = stageCtx.frameData->sceneResources.skyboxDescriptorSet;
    const auto  renderArea = Rect2D{.pos = {0, 0}, .extent = viewExtent.toVec2()};

    (void)graph.addPass(
        makeViewGraphName(kTopologyPassTransparentLit, viewId),
        [color, depth, renderArea](RGPassBuilder& passBuilder) {
            passBuilder.declareRaster({
                .renderArea = renderArea,
                .layerCount = 1,
                .colors     = {{
                    .color       = color,
                    .loadOp      = EAttachmentLoadOp::Load,
                    .storeOp     = EAttachmentStoreOp::Store,
                    .finalLayout = EImageLayout::ShaderReadOnlyOptimal,
                }},
                .depth = RGDepthAttachmentDesc{
                    .depth       = depth,
                    .loadOp      = EAttachmentLoadOp::Load,
                    .storeOp     = EAttachmentStoreOp::Store,
                    .finalLayout = EImageLayout::ShaderReadOnlyOptimal,
                },
            });
        },
        [stageCtx,
         frameBinding,
         environmentLightingDS,
         skyboxDS,
         shadowDS,
         litPasses         = &_litPasses,
         unlitPass         = &_unlitPass](RGRenderContext& rgCtx) {
            rgCtx.beginDeclaredRasterRendering();
            ForwardLitPasses::DrawContext litContext{
                .stageCtx                        = stageCtx,
                .environmentLightingDescriptorSet = environmentLightingDS,
                .skyboxDescriptorSet             = skyboxDS,
                .depthBufferShadowDS             = shadowDS,
                .skinningDS                      = frameBinding.skinningDescriptorSet,
                .pbrFrameDescriptorSet           = frameBinding.pbrFrameDescriptorSet,
                .phongFrameDescriptorSet         = frameBinding.phongFrameDescriptorSet,
            };
            litPasses->drawTransparentPBR(litContext);
            litPasses->drawTransparentPhong(litContext);

            ForwardUnlitPass::DrawContext unlitContext{
                .stageCtx                = stageCtx,
                .skinningDS              = frameBinding.skinningDescriptorSet,
                .unlitFrameDescriptorSet = frameBinding.unlitFrameDescriptorSet,
            };
            unlitPass->drawTransparent(unlitContext);
            rgCtx.endRendering();
        });
}

void DeferredRenderPipeline::buildDebugNormalsPass(RenderGraph& graph,
                                                   const RenderStageContext& stageCtx,
                                                   const DeferredFrameResourceSet::Binding& frameBinding,
                                                   const DeferredFrameResourceSet::ViewResources* viewResources,
                                                   Extent2D viewExtent,
                                                   uint64_t viewId,
                                                   DeferredFrameGraphResources& graphResources)
{
    // Off means no pass at all: the frame's recording stays identical to a build without this
    // feature, which a pass that draws nothing would not guarantee.
    const DebugNormalSettings settings =
        _debugRenderSystem ? _debugRenderSystem->buildNormalSettings() : DebugNormalSettings{};
    if (!settings.bEnabled) {
        return;
    }

    const auto color = graphResources.textures.overlayInput;
    const auto depth = graphResources.textures.gBufferDepth;

    (void)graph.addPass(
        makeViewGraphName("Deferred DebugNormals", viewId),
        [color, depth, viewExtent](RGPassBuilder& passBuilder) {
            passBuilder.declareRaster({
                .renderArea = {.pos = {0, 0}, .extent = viewExtent.toVec2()},
                .layerCount = 1,
                .colors = {{
                    .color       = color,
                    .loadOp      = EAttachmentLoadOp::Load,
                    .storeOp     = EAttachmentStoreOp::Store,
                    .finalLayout = EImageLayout::ShaderReadOnlyOptimal,
                }},
                .depth = RGDepthAttachmentDesc{
                    .depth       = depth,
                    .loadOp      = EAttachmentLoadOp::Load,
                    .storeOp     = EAttachmentStoreOp::Store,
                    .finalLayout = EImageLayout::ShaderReadOnlyOptimal,
                },
            });
        },
        [stageCtx,
         debugNormalPass = &_debugNormalPass,
         settings,
         skinningDescriptorSet = frameBinding.skinningDescriptorSet,
         bindings = viewResources ? viewResources->debugNormals : DebugNormalPassBindings{}](
            RGRenderContext& rgCtx) {
            const auto viewExtent = rgCtx.getRasterPassExecutionParams().getRenderExtent();
            rgCtx.beginDeclaredRasterRendering();
            if (stageCtx.frameData) {
                debugNormalPass->execute(&rgCtx.getCommandBuffer(),
                                         viewExtent.width,
                                         viewExtent.height,
                                         stageCtx.frameData->viewProjection,
                                         *stageCtx.frameData,
                                         skinningDescriptorSet,
                                         bindings,
                                         settings);
            }
            rgCtx.endRendering();
        });
}

void DeferredRenderPipeline::buildEntityIdPass(RenderGraph& graph,
                                               const RenderStageContext& stageCtx,
                                               const DeferredFrameResourceSet::Binding& frameBinding,
                                               const DeferredFrameResourceSet::ViewResources* viewResources,
                                               const ViewOverlayStage::FrameInputs* overlayInputs,
                                               Extent2D viewExtent,
                                               uint64_t viewId,
                                               DeferredFrameGraphResources& graphResources)
{
    const auto entityId = graphResources.textures.entityId;
    const auto depth    = graphResources.textures.gBufferDepth;

    std::vector<EntityIdBillboard> billboards;
    if (overlayInputs) {
        billboards.reserve(overlayInputs->billboards.size());
        for (const auto& billboard : overlayInputs->billboards) {
            billboards.push_back(EntityIdBillboard{
                .worldCenter = billboard.worldCenter,
                .worldSize   = billboard.worldSize,
                .entityId    = billboard.entityId,
            });
        }
    }

    (void)graph.addPass(
        makeViewGraphName("Deferred EntityId", viewId),
        [entityId, depth, viewExtent](RGPassBuilder& passBuilder) {
            passBuilder.declareRaster({
                .renderArea = {.pos = {0, 0}, .extent = viewExtent.toVec2()},
                .layerCount = 1,
                .colors = {{
                    .color       = entityId,
                    .clearValue  = ClearValue(0.0f, 0.0f, 0.0f, 0.0f),
                    .loadOp      = EAttachmentLoadOp::Clear,
                    .storeOp     = EAttachmentStoreOp::Store,
                    .finalLayout = EImageLayout::ColorAttachmentOptimal,
                }},
                .depth = RGDepthAttachmentDesc{
                    .depth       = depth,
                    .loadOp      = EAttachmentLoadOp::Load,
                    .storeOp     = EAttachmentStoreOp::Store,
                    .finalLayout = EImageLayout::ShaderReadOnlyOptimal,
                },
            });
        },
        [stageCtx, entityIdPass = &_entityIdPass, frameBinding, entityIdBindings = viewResources ? viewResources->entityId : EntityIdPassBindings{}, billboards = std::move(billboards)](RGRenderContext& rgCtx) {
            const auto viewExtent = rgCtx.getRasterPassExecutionParams().getRenderExtent();
            rgCtx.beginDeclaredRasterRendering();
            if (entityIdPass && stageCtx.frameData) {
                entityIdPass->execute(&rgCtx.getCommandBuffer(),
                                      viewExtent.width,
                                      viewExtent.height,
                                      stageCtx.frameData->projection * stageCtx.frameData->view,
                                      stageCtx.frameData->view,
                                      *stageCtx.frameData,
                                      frameBinding.skinningDescriptorSet,
                                      entityIdBindings,
                                      billboards);
            }
            rgCtx.endRendering();
        });
}

void DeferredRenderPipeline::buildPostprocessPass(RenderGraph& graph,
                                                  const DeferredFrameResourceSet::ViewResources* viewResources,
                                                  FrameContext* postContext,
                                                  Extent2D viewExtent,
                                                  bool bPostprocessOutputIsSRGB,
                                                  uint64_t viewId,
                                                  DeferredFrameGraphResources& graphResources)
{
    const auto postprocessOutput = _postProcessStage.appendFinalizeGraphPasses(
        graph,
        PostProcessingStage::FinalizePassParams{
            .input         = graphResources.textures.overlayInput,
            .output        = graphResources.textures.postprocessOutput.value_or(RGTextureHandle{}),
            .inputExtent   = viewExtent,
            .bOutputIsSRGB = bPostprocessOutputIsSRGB,
            .postContext   = postContext,
            .viewId        = viewId,
            .toneMap       = viewResources ? viewResources->post.toneMap : ToneMapPassBindings{},
        });
    if (postprocessOutput.isValid()) {
        graphResources.textures.postprocessOutput = postprocessOutput;
    }
}

} // namespace ya
