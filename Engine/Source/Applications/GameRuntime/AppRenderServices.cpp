#include "GameRuntime/AppRenderServices.h"

#include "GameRuntime/AppRenderState.h"

#include "Core/Log.h"
#include "RHI/Core/Swapchain.h"
#include "Render3D/Common/RenderViewOutput.h"
#include "Render3D/RenderRuntime.h"
#include "Render3D/Services/DebugRenderSystem.h"
#include "Render3D/Services/RenderDiagnosticsService.h"

#include <algorithm>

namespace ya
{

AppRenderState& AppRenderServices::state() const
{
    YA_CORE_ASSERT(_subsystem, "Render services are not available");
    return _subsystem->state();
}

IRender* AppRenderServices::getRender() const
{
    return _subsystem && _subsystem->device() ? _subsystem->device()->getRender() : nullptr;
}

IRenderSurfaceContext* AppRenderServices::getHostSurface() const
{
    IRender* render = getRender();
    if (!render || !_subsystem) {
        return nullptr;
    }
    // The app names the surface it presents through; the renderer has no
    // default window to fall back to.
    return render->findSurface(state().hostSurfaceId);
}

SurfaceId AppRenderServices::getHostSurfaceId() const
{
    return _subsystem ? state().hostSurfaceId : SurfaceId{};
}

std::shared_ptr<ShaderStorage> AppRenderServices::getShaderStorage() const
{
    return _subsystem && _subsystem->device() ? _subsystem->device()->getShaderStorage() : nullptr;
}

RenderRuntime* AppRenderServices::getDeviceState() const
{
    return _subsystem ? _subsystem->device() : nullptr;
}

bool AppRenderServices::wasSceneRenderedLastTick(const Scene* scene) const
{
    if (!_subsystem || !scene) {
        return false;
    }
    const auto& rendered = state().renderedScenesLastTick;
    return std::find(rendered.begin(), rendered.end(), scene) != rendered.end();
}

void AppRenderServices::setRenderScale(float scale)
{
    YA_CORE_ASSERT(_subsystem, "Render services are not available");
    state().hostSettings.renderScale = scale;
}

float AppRenderServices::getRenderScale() const
{
    YA_CORE_ASSERT(_subsystem, "Render services are not available");
    return state().hostSettings.renderScale;
}

void AppRenderServices::setRenderResolution(Extent2D resolution)
{
    YA_CORE_ASSERT(_subsystem, "Render services are not available");
    state().hostSettings.renderResolution = resolution;
    state().hostSettings.resolutionPolicy = EHostResolutionPolicy::ExplicitStretch;
}

void AppRenderServices::seedRenderResolution(Extent2D resolution)
{
    YA_CORE_ASSERT(_subsystem, "Render services are not available");
    if (resolution.width == 0 || resolution.height == 0) {
        return;
    }
    state().hostSettings.renderResolution = resolution;
}

void AppRenderServices::holdRenderResolution()
{
    YA_CORE_ASSERT(_subsystem, "Render services are not available");
    state().hostSettings.resolutionPolicy = EHostResolutionPolicy::Hold;
}

void AppRenderServices::adoptWindowClientSize(Extent2D drawableSize)
{
    if (!_subsystem || state().hostSettings.resolutionPolicy != EHostResolutionPolicy::FollowWindow) {
        return;
    }
    if (drawableSize.width == 0 || drawableSize.height == 0) {
        return;
    }
    state().hostSettings.renderResolution = drawableSize;
}

void AppRenderServices::setPixelDensity(float density)
{
    YA_CORE_ASSERT(_subsystem, "Render services are not available");
    state().hostSettings.pixelDensity = density > 0.0f ? density : 1.0f;
}

float AppRenderServices::getPixelDensity() const
{
    YA_CORE_ASSERT(_subsystem, "Render services are not available");
    return state().hostSettings.pixelDensity;
}

void AppRenderServices::setLogicalViewport(const Rect2D& viewport)
{
    YA_CORE_ASSERT(_subsystem, "Render services are not available");
    state().hostSettings.logicalViewport = viewport;
}

const Rect2D& AppRenderServices::getLogicalViewport() const
{
    YA_CORE_ASSERT(_subsystem, "Render services are not available");
    return state().hostSettings.logicalViewport;
}

Extent2D AppRenderServices::getRenderResolution() const
{
    YA_CORE_ASSERT(_subsystem, "Render services are not available");
    return state().hostSettings.renderResolution;
}

ShadowSettings& AppRenderServices::getShadowSettings()
{
    YA_CORE_ASSERT(_subsystem, "Render services are not available");
    return state().shadowSettings;
}

const ShadowSettings& AppRenderServices::getShadowSettings() const
{
    YA_CORE_ASSERT(_subsystem, "Render services are not available");
    return state().shadowSettings;
}

bool AppRenderServices::isShadowMappingEnabled() const
{
    return _subsystem && _subsystem->device() && _subsystem->device()->isShadowMappingEnabled();
}

std::shared_ptr<ImageResource> AppRenderServices::getShadowDirectionalDepthResource() const
{
    return _subsystem && _subsystem->device() ? _subsystem->device()->getShadowDirectionalDepthResource() : nullptr;
}

std::shared_ptr<ImageResource> AppRenderServices::getShadowPointFaceDepthResource(uint32_t pointLightIndex, uint32_t faceIndex) const
{
    return _subsystem && _subsystem->device()
             ? _subsystem->device()->getShadowPointFaceDepthResource(pointLightIndex, faceIndex)
             : nullptr;
}

bool AppRenderServices::isGradingEnabled() const
{
    return _subsystem && _subsystem->device() && _subsystem->device()->isGradingEnabled();
}

const HostRenderSettings& AppRenderServices::getHostRenderSettings() const
{
    YA_CORE_ASSERT(_subsystem, "Render services are not available");
    return state().hostSettings;
}

const DisplayedView& AppRenderServices::getDisplayedView() const
{
    YA_CORE_ASSERT(_subsystem, "Render services are not available");
    return state().displayedView;
}

bool AppRenderServices::hasRenderer() const
{
    return _subsystem != nullptr && _subsystem->device() != nullptr;
}

ERenderPipelineKind AppRenderServices::getRenderPipelineKind() const
{
    return _subsystem && _subsystem->device() ? _subsystem->device()->getRenderPipeline()
                                    : ERenderPipelineKind::Deferred;
}

ERenderPipelineKind AppRenderServices::getPendingRenderPipelineKind() const
{
    return _subsystem && _subsystem->device() ? _subsystem->device()->getPendingRenderPipeline()
                                    : ERenderPipelineKind::Deferred;
}

void AppRenderServices::setPendingRenderPipelineKind(ERenderPipelineKind kind)
{
    YA_CORE_ASSERT(_subsystem && _subsystem->device(), "RenderRuntime is not available");
    _subsystem->device()->setPendingRenderPipeline(kind);
}

void AppRenderServices::requestRenderPipelineReload()
{
    YA_CORE_ASSERT(_subsystem && _subsystem->device(), "RenderRuntime is not available");
    _subsystem->device()->requestActivePipelineReload();
}

RenderPipelineSettings AppRenderServices::getRenderPipelineSettings() const
{
    return _subsystem && _subsystem->device() ? _subsystem->device()->resolveActivePipelineSettings()
                                    : RenderPipelineSettings{};
}

void AppRenderServices::setRenderPipelineSettings(const RenderPipelineSettings& settings)
{
    YA_CORE_ASSERT(_subsystem && _subsystem->device(), "RenderRuntime is not available");
    _subsystem->device()->requestActivePipelineSettings(settings);
}

const std::vector<RGTopologyDescription>* AppRenderServices::getFrameGraphTopologies() const
{
    return _subsystem && _subsystem->device() ? &_subsystem->device()->getFrameGraphTopologies() : nullptr;
}

const RenderViewOutput* AppRenderServices::getDisplayedViewOutput() const
{
    return getViewOutput(_subsystem ? state().displayedView.viewId : 0);
}

SceneViewId AppRenderServices::getDisplayedViewId() const
{
    return _subsystem ? state().displayedView.viewId : 0;
}

EFormat::T AppRenderServices::getViewDepthFormat() const
{
    return _subsystem && _subsystem->device() ? _subsystem->device()->getViewDepthFormat() : EFormat::Undefined;
}

EFormat::T AppRenderServices::getPostprocessColorFormat() const
{
    return _subsystem && _subsystem->device() ? _subsystem->device()->getPostprocessColorFormat() : EFormat::Undefined;
}

ScreenDrawPipelines* AppRenderServices::getScreenDrawPipelines() const
{
    return _subsystem && _subsystem->device() ? &_subsystem->device()->screenDrawPipelines() : nullptr;
}

WorldDrawPipelines* AppRenderServices::getWorldDrawPipelines() const
{
    return _subsystem && _subsystem->device() ? &_subsystem->device()->worldDrawPipelines() : nullptr;
}

void AppRenderServices::setGradingEnabled(bool bEnabled)
{
    if (_subsystem && _subsystem->device()) {
        _subsystem->device()->setGradingEnabled(bEnabled);
    }
}

bool AppRenderServices::isRenderDocCaptureTerminal() const
{
    return (_subsystem && _subsystem->device())
               ? _subsystem->device()->getDiagnosticsService().isAutomationRenderDocCaptureTerminal()
               : true;
}

const RenderViewOutput* AppRenderServices::getViewOutput(SceneViewId viewId) const
{
    return (_subsystem && _subsystem->device())
               ? _subsystem->device()->getViewOutput(state().displayedView.flightSlot, viewId)
               : nullptr;
}

RenderViewportSnapshot AppRenderServices::buildViewportSnapshot(Scene* inspectScene) const
{
    return (_subsystem && _subsystem->device())
               ? _subsystem->device()->buildViewportSnapshot(state().displayedView.flightSlot,
                                                      state().displayedView.viewId,
                                                      inspectScene)
               : RenderViewportSnapshot{};
}

RenderTargetCatalog AppRenderServices::buildRenderTargetCatalog() const
{
    // The window this app presents: which one that is belongs here, at the app,
    // not inside the renderer as an implicit "primary". Picking per display root
    // is AB4-2b, when a frame can present more than one.
    //
    // Assembled from the renderer's published data, here at the app: the
    // presentation entry from the surface this app names, plus the active
    // strategy's per-View entries. The renderer publishes both and assembles
    // no panel views.
    RenderTargetCatalog catalog{};
    if (!_subsystem || !_subsystem->device()) {
        return catalog;
    }
    IRenderSurfaceContext* hostSurface = getHostSurface();
    if (auto presentationImage =
            hostSurface ? _subsystem->device()->getPresentationImageShared(*hostSurface) : nullptr) {
        auto* swapchain = hostSurface->getSwapchain();
        catalog.entries.push_back({
            .label            = "Presentation",
            .owner            = RenderTargetCatalog::Entry::EOwner::Presentation,
            .colorFormats     = {presentationImage->getFormat()},
            .colorAttachments = {presentationImage},
            .extent           = presentationImage->getExtent(),
            .frameBufferCount = swapchain ? swapchain->getImageCount() : 1,
            .bSwapChainTarget = true,
            .bEditable        = false,
        });
    }
    _subsystem->device()->appendRenderTargetEntries(catalog);
    return catalog;
}

void AppRenderServices::requestRenderTargetFormat(const RenderTargetFormatCommand& command)
{
    if (_subsystem && _subsystem->device()) {
        _subsystem->device()->requestRenderTargetFormat(command);
    }
}

DebugPrimitives::SettingsSnapshot AppRenderServices::getDebugRenderSettings() const
{
    return _subsystem && _subsystem->device()
               ? _subsystem->device()->getDebugRenderSystem().buildSettingsSnapshot()
               : DebugPrimitives::SettingsSnapshot{};
}

void AppRenderServices::requestDebugRenderSettings(const DebugPrimitives::SettingsSnapshot& settings)
{
    if (_subsystem && _subsystem->device()) {
        _subsystem->device()->getDebugRenderSystem().requestSettings(settings);
    }
}

RenderDiagnosticsService::RenderDocPanelState AppRenderServices::getRenderDocPanelState() const
{
    return _subsystem && _subsystem->device()
               ? _subsystem->device()->getDiagnosticsService().buildRenderDocPanelState()
               : RenderDiagnosticsService::RenderDocPanelState{};
}

void AppRenderServices::requestRenderDocCaptureEnabled(bool bEnabled)
{
    if (_subsystem && _subsystem->device()) {
        _subsystem->device()->getDiagnosticsService().requestRenderDocCaptureEnabled(bEnabled);
    }
}

void AppRenderServices::requestRenderDocHUDVisible(bool bVisible)
{
    if (_subsystem && _subsystem->device()) {
        _subsystem->device()->getDiagnosticsService().requestRenderDocHUDVisible(bVisible);
    }
}

void AppRenderServices::requestRenderDocCaptureNextFrame()
{
    if (_subsystem && _subsystem->device()) {
        _subsystem->device()->getDiagnosticsService().requestRenderDocCaptureNextFrame();
    }
}

void AppRenderServices::requestRenderDocCaptureAfterFrames(uint32_t frameCount)
{
    if (_subsystem && _subsystem->device()) {
        _subsystem->device()->getDiagnosticsService().requestRenderDocCaptureAfterFrames(frameCount);
    }
}

} // namespace ya
