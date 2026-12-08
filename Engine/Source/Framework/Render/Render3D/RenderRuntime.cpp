#include "Render3D/RenderRuntime.h"
#include "Render3D/Common/RenderRuntimeHostServices.h"

#include "Render3D/Services/DebugRenderSystem.h"
#include "Core/Profiling/PerfKeys.h"
#include "Core/Profiling/PerfState.h"
#include "Render3D/Deferred/DeferredRenderPipeline.h"
#include "Render3D/Common/RenderOverlay.h"
#include "RHI/Core/CommandBuffer.h"
#include "RHI/Core/ImageResource.h"
#include "RHI/Core/RenderSurfaceContext.h"
#include "RHI/Core/Texture.h"
#include "RHI/Core/Swapchain.h"
#include "RHI/Render.h"
#include "Render3D/Forward/ForwardRenderPipeline.h"
#include "Render3D/Services/RenderPipelineController.h"

#include <format>
#include <limits>
#include <vector>

namespace ya
{

void RenderRuntime::prepareDerivedState(std::span<Scene* const> scenes, float dt)
{
    // Each processor resolves work per Scene, so the second Scene of the tick
    // cannot drop or overwrite the first one's.
    // Skinning buffers are scene-keyed the same way: a Scene this tick no
    // longer renders has its flight buffers retired here.
    YA_PROFILE_SCOPE("RenderRuntime::prepareDerivedState");
    _skinningCache.dropScenesAbsentFrom(scenes);
    if (_environmentLightingProcessor) {
        _environmentLightingProcessor->prepareScenes(scenes, dt);
    }
    if (_terrainProcessor) {
        YA_PROFILE_SCOPE("ResourceResolve/Terrain");
        _terrainProcessor->prepareScenes(scenes, dt);
    }
    if (_gameplayResourceBinding) {
        YA_PROFILE_SCOPE("ResourceResolve/GameplayBinding");
        _gameplayResourceBinding->prepareScenes(scenes, dt);
    }
    for (Scene* scene : scenes) {
        if (!scene) {
            continue;
        }
        (void)_sharedResourceProvider.getSceneSkyboxDescriptorSet(scene);
        (void)_sharedResourceProvider.getSceneEnvironmentLightingDescriptorSet(scene);
    }
}

EFormat::T RenderRuntime::getPostprocessColorFormat() const
{
    if (const IRenderPipeline* pipeline = getActivePipeline()) {
        return pipeline->getPostprocessColorFormat();
    }
    return EFormat::Undefined;
}

void RenderRuntime::appendRenderTargetEntries(RenderTargetCatalog& catalog) const
{
    if (auto* pipeline = getActivePipeline()) {
        pipeline->appendRenderTargetEntries(catalog);
    }
}

IRenderPipeline* RenderRuntime::getActivePipeline() const
{
    return _pipelineCoordinator.getActivePipeline();
}

uint64_t RenderRuntime::getHostTick() const
{
    return _clockState ? _clockState->hostTick : 0;
}

double RenderRuntime::getElapsedTimeSeconds() const
{
    return _clockState ? static_cast<double>(_clockState->elapsedTimeMS) / 1000.0 : 0.0;
}

EnvironmentLightingProcessor* RenderRuntime::getEnvironmentLightingProcessor() const
{
    return _environmentLightingProcessor.get();
}

bool RenderRuntime::isShadowMappingEnabled() const
{
    if (auto* pipeline = getActivePipeline()) {
        return pipeline->isShadowMappingEnabled();
    }
    return false;
}

std::shared_ptr<ImageResource> RenderRuntime::getPresentationImageShared(
    IRenderSurfaceContext& surface) const
{
    // Non-creating: a reader asks what the window shows, and a surface no frame
    // has ever presented through shows nothing -- building its images to answer
    // would be a side effect of a query.
    SurfacePresentation* presentation = findSurfacePresentation(surfaceIdOf(surface));
    return presentation ? presentation->currentImageShared() : nullptr;
}

bool RenderRuntime::isGradingEnabled() const
{
    if (auto* pipeline = getActivePipeline()) {
        return pipeline->isGradingEnabled();
    }
    return false;
}

void RenderRuntime::setGradingEnabled(bool bEnabled)
{
    // No active strategy yet is a real state (a device whose first frame has not
    // been built): there is nothing to switch, and the caller's answer does not
    // silently become "the next pipeline starts with it off".
    if (auto* pipeline = getActivePipeline()) {
        pipeline->setGradingEnabled(bEnabled);
    }
}

void RenderRuntime::setDebugMode(int mode)
{
    // Same shape as setGradingEnabled, for the same reason: a device whose first
    // frame has not been built has no strategy to switch, and holding the value
    // for later would make "it did not apply" look like "it applied".
    if (auto* pipeline = getActivePipeline()) {
        pipeline->setDebugMode(mode);
    }
}

int RenderRuntime::getDebugMode() const
{
    auto* pipeline = getActivePipeline();
    return pipeline ? pipeline->getDebugMode() : 0;
}

RenderPipelineDebugOutputCatalog RenderRuntime::buildPipelineDebugOutputCatalog(uint32_t   flightSlot,
                                                                                    SceneViewId viewId) const
{
    RenderPipelineDebugOutputCatalog catalog{};
    auto* pipeline = getActivePipeline();
    if (!pipeline) {
        return catalog;
    }

    catalog.bShadowMappingEnabled   = pipeline->isShadowMappingEnabled();
    catalog.shadowMaps              = pipeline->getShadowMapResources();

    if (const auto* output = getViewOutput(flightSlot, viewId)) {
        catalog.viewOutputImageOwner    = output->color;
        catalog.viewDepthImageOwner     = output->depth;
        catalog.postprocessOutputImageOwner = (output->display && output->display != output->color)
            ? output->display
            : nullptr;
        catalog.bloomExtractOwner           = output->bloomExtract;
        catalog.bloomBlurOwner              = output->bloomBlur;
        catalog.bloomCompositeOwner         = output->bloomComposite;
        catalog.ssaoOwner                   = output->ssao;
        catalog.ssrReflectionOwner          = output->ssrReflection;
        catalog.viewNormalsOwner            = output->viewNormals;
        catalog.taaHistoryWeightOwner       = output->taaHistoryWeight;
        catalog.taaVelocityOwner            = output->taaVelocity;
        catalog.gBufferColorOwners          = output->gBufferColors;
        return catalog;
    }

    return catalog;
}

EFormat::T RenderRuntime::getViewDepthFormat() const
{
    if (const IRenderPipeline* pipeline = getActivePipeline()) {
        return pipeline->getViewDepthFormat();
    }
    return EFormat::Undefined;
}

ViewportDebugCatalogInput RenderRuntime::makeViewportDebugCatalogInput(uint32_t   flightSlot,
                                                                          SceneViewId viewId,
                                                                          Scene*      inspectScene) const
{
    // The one place that decides which of this renderer's resources the
    // inspector may show. Everything downstream is a pure function of this
    // value, so "what the panel displays" cannot drift from what the device
    // actually published.
    ViewportDebugCatalogInput input;
    input.bForwardPipeline  = (_pipelineCoordinator.getRenderPipeline() == ERenderPipeline::Forward);
    input.bDeferredPipeline = _pipelineCoordinator.hasDeferredPipeline();
    input.debugOutputs      = buildPipelineDebugOutputCatalog(flightSlot, viewId);
    input.brdfLut           = _sharedResourceProvider.getBrdfLutTextureShared();
    input.environmentLighting = (inspectScene && _environmentLightingProcessor)
        ? _environmentLightingProcessor->findSceneWork(*inspectScene)
        : nullptr;
    input.inspectScene        = inspectScene;
    return input;
}

RenderRuntime::ERenderPipeline RenderRuntime::resolveActivePipelineKind() const
{
    return _pipelineCoordinator.getRenderPipeline();
}

RenderPipelineSettings RenderRuntime::resolveActivePipelineSettings() const
{
    // No pipeline (between a switch and its rebuild) is a real answer: the
    // default value names Deferred, which is what the coordinator selects when
    // nothing has been asked for yet.
    if (const IRenderPipeline* pipeline = getActivePipeline()) {
        return pipeline->resolveSettings();
    }
    return {};
}

void RenderRuntime::requestActivePipelineSettings(const RenderPipelineSettings& settings)
{
    if (IRenderPipeline* pipeline = getActivePipeline()) {
        pipeline->requestSettings(settings);
    }
}

const std::vector<RGTopologyDescription>& RenderRuntime::getFrameGraphTopologies() const
{
    return _frameGraphTopologies;
}

void RenderRuntime::requestDebugExports(SceneViewId viewId, bool bRequested)
{
    // Stored, not forwarded: the request is resolved into each View's recording
    // input at record time (see recordViewFamilies), so nothing here depends on
    // which pipeline will build the graph -- and a frame recorded before any
    // pipeline exists cannot leave the request behind in one.
    _debugExportView = (bRequested && viewId != 0) ? std::optional<SceneViewId>(viewId) : std::nullopt;
    if (!_debugExportView.has_value()) {
        _reportedUnmatchedDebugExport.reset();
    }
}

void RenderRuntime::requestRenderTargetFormat(const RenderTargetFormatCommand& command)
{
    _pipelineCoordinator.requestRenderTargetFormat(command);
}

DebugRenderSystem& RenderRuntime::getDebugRenderSystem() const
{
    return DebugRenderSystem::get();
}

} // namespace ya
