#include "GameRuntime/AppRenderSubsystem.h"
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
    return _subsystem && _subsystem->runtime() ? _subsystem->runtime()->getRender() : nullptr;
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
    return _subsystem && _subsystem->runtime() ? _subsystem->runtime()->getShaderStorage() : nullptr;
}

RenderRuntime* AppRenderServices::getRenderRuntime() const
{
    return _subsystem ? _subsystem->runtime() : nullptr;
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
    return _subsystem && _subsystem->runtime() && _subsystem->runtime()->isShadowMappingEnabled();
}

bool AppRenderServices::isGradingEnabled() const
{
    return _subsystem && _subsystem->runtime() && _subsystem->runtime()->isGradingEnabled();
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

bool AppRenderServices::hasRenderRuntime() const
{
    return _subsystem != nullptr && _subsystem->runtime() != nullptr;
}

ERenderPipelineKind AppRenderServices::getRenderPipelineKind() const
{
    return _subsystem && _subsystem->runtime() ? _subsystem->runtime()->getRenderPipeline()
                                    : ERenderPipelineKind::Deferred;
}

ERenderPipelineKind AppRenderServices::getPendingRenderPipelineKind() const
{
    return _subsystem && _subsystem->runtime() ? _subsystem->runtime()->getPendingRenderPipeline()
                                    : ERenderPipelineKind::Deferred;
}

void AppRenderServices::setPendingRenderPipelineKind(ERenderPipelineKind kind)
{
    YA_CORE_ASSERT(_subsystem && _subsystem->runtime(), "RenderRuntime is not available");
    _subsystem->runtime()->setPendingRenderPipeline(kind);
}

void AppRenderServices::requestRenderPipelineReload()
{
    YA_CORE_ASSERT(_subsystem && _subsystem->runtime(), "RenderRuntime is not available");
    _subsystem->runtime()->requestActivePipelineReload();
}

ERenderAPI::T AppRenderServices::getRenderAPI() const
{
    return _subsystem && _subsystem->runtime() ? _subsystem->runtime()->getRenderAPI() : ERenderAPI::None;
}

ERenderAPI::T AppRenderServices::getPendingRenderAPI() const
{
    return _subsystem && _subsystem->runtime() ? _subsystem->runtime()->getPendingRenderAPI()
                                               : ERenderAPI::None;
}

ERenderAPI::T AppRenderServices::getWindowRenderAPI() const
{
    return _subsystem && _subsystem->runtime() ? _subsystem->runtime()->getWindowRenderAPI()
                                               : ERenderAPI::None;
}

bool AppRenderServices::canSwitchRenderAPI(ERenderAPI::T api) const
{
    return _subsystem && _subsystem->runtime() && _subsystem->runtime()->canSwitchRenderAPI(api);
}

bool AppRenderServices::requestRenderAPIChange(ERenderAPI::T api)
{
    if (!_subsystem || !_subsystem->runtime()) {
        return false;
    }
    RenderRuntime* runtime = _subsystem->runtime();
    // Ask the same two gates the apply step asks, so a caller is told the request was refused
    // instead of being handed a staged value that would be dropped at the boundary.
    if (api != ERenderAPI::None && api != runtime->getRenderAPI() && !runtime->canSwitchRenderAPI(api)) {
        return false;
    }
    runtime->requestAPIChange(api);
    return runtime->getPendingRenderAPI() != ERenderAPI::None || api == runtime->getRenderAPI();
}

RenderPipelineSettings AppRenderServices::getRenderPipelineSettings() const
{
    return _subsystem && _subsystem->runtime() ? _subsystem->runtime()->resolveActivePipelineSettings()
                                    : RenderPipelineSettings{};
}

void AppRenderServices::setRenderPipelineSettings(const RenderPipelineSettings& settings)
{
    YA_CORE_ASSERT(_subsystem && _subsystem->runtime(), "RenderRuntime is not available");
    _subsystem->runtime()->requestActivePipelineSettings(settings);
}

const std::vector<RGTopologyDescription>* AppRenderServices::getFrameGraphTopologies() const
{
    return _subsystem && _subsystem->runtime() ? &_subsystem->runtime()->getFrameGraphTopologies() : nullptr;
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
    return _subsystem && _subsystem->runtime() ? _subsystem->runtime()->getViewDepthFormat() : EFormat::Undefined;
}

EFormat::T AppRenderServices::getPostprocessColorFormat() const
{
    return _subsystem && _subsystem->runtime() ? _subsystem->runtime()->getPostprocessColorFormat() : EFormat::Undefined;
}

ScreenDrawPipelines* AppRenderServices::getScreenDrawPipelines() const
{
    return _subsystem && _subsystem->runtime() ? &_subsystem->runtime()->screenDrawPipelines() : nullptr;
}

WorldDrawPipelines* AppRenderServices::getWorldDrawPipelines() const
{
    return _subsystem && _subsystem->runtime() ? &_subsystem->runtime()->worldDrawPipelines() : nullptr;
}

void AppRenderServices::setGradingEnabled(bool bEnabled)
{
    if (_subsystem && _subsystem->runtime()) {
        _subsystem->runtime()->setGradingEnabled(bEnabled);
    }
}

bool AppRenderServices::isRenderDocCaptureTerminal() const
{
    return (_subsystem && _subsystem->runtime())
               ? _subsystem->runtime()->getDiagnosticsService().isAutomationRenderDocCaptureTerminal()
               : true;
}

const RenderViewOutput* AppRenderServices::getViewOutput(SceneViewId viewId) const
{
    return (_subsystem && _subsystem->runtime())
               ? _subsystem->runtime()->getViewOutput(state().displayedView.flightSlot, viewId)
               : nullptr;
}

RenderViewportSnapshot AppRenderServices::buildViewportSnapshot(Scene* inspectScene) const
{
    return (_subsystem && _subsystem->runtime())
               ? _subsystem->runtime()->buildViewportSnapshot(state().displayedView.flightSlot,
                                                      state().displayedView.viewId,
                                                      inspectScene)
               : RenderViewportSnapshot{};
}

void AppRenderServices::requestDebugExports(SceneViewId viewId, bool bRequested)
{
    if (_subsystem && _subsystem->runtime()) {
        _subsystem->runtime()->requestDebugExports(viewId, bRequested);
    }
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
    if (!_subsystem || !_subsystem->runtime()) {
        return catalog;
    }
    IRenderSurfaceContext* hostSurface = getHostSurface();
    if (auto presentationImage =
            hostSurface ? _subsystem->runtime()->getPresentationImageShared(*hostSurface) : nullptr) {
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
    _subsystem->runtime()->appendRenderTargetEntries(catalog);
    return catalog;
}

void AppRenderServices::requestRenderTargetFormat(const RenderTargetFormatCommand& command)
{
    if (_subsystem && _subsystem->runtime()) {
        _subsystem->runtime()->requestRenderTargetFormat(command);
    }
}

DebugPrimitives::SettingsSnapshot AppRenderServices::getDebugRenderSettings() const
{
    return _subsystem && _subsystem->runtime()
               ? _subsystem->runtime()->getDebugRenderSystem().buildSettingsSnapshot()
               : DebugPrimitives::SettingsSnapshot{};
}

void AppRenderServices::requestDebugRenderSettings(const DebugPrimitives::SettingsSnapshot& settings)
{
    if (_subsystem && _subsystem->runtime()) {
        _subsystem->runtime()->getDebugRenderSystem().requestSettings(settings);
    }
}

RenderDiagnosticsService::RenderDocPanelState AppRenderServices::getRenderDocPanelState() const
{
    return _subsystem && _subsystem->runtime()
               ? _subsystem->runtime()->getDiagnosticsService().buildRenderDocPanelState()
               : RenderDiagnosticsService::RenderDocPanelState{};
}

void AppRenderServices::requestRenderDocCaptureEnabled(bool bEnabled)
{
    if (_subsystem && _subsystem->runtime()) {
        _subsystem->runtime()->getDiagnosticsService().requestRenderDocCaptureEnabled(bEnabled);
    }
}

void AppRenderServices::requestRenderDocHUDVisible(bool bVisible)
{
    if (_subsystem && _subsystem->runtime()) {
        _subsystem->runtime()->getDiagnosticsService().requestRenderDocHUDVisible(bVisible);
    }
}

void AppRenderServices::requestRenderDocCaptureNextFrame()
{
    if (_subsystem && _subsystem->runtime()) {
        _subsystem->runtime()->getDiagnosticsService().requestRenderDocCaptureNextFrame();
    }
}

void AppRenderServices::requestRenderDocCaptureAfterFrames(uint32_t frameCount)
{
    if (_subsystem && _subsystem->runtime()) {
        _subsystem->runtime()->getDiagnosticsService().requestRenderDocCaptureAfterFrames(frameCount);
    }
}

} // namespace ya
