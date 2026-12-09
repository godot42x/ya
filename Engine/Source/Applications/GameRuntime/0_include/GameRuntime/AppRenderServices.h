#pragma once

#include "GameRuntime/HostRenderSettings.h"
#include "GameRuntime/DisplayedView.h"
#include "Render3D/Common/RenderPipelineSettings.h"
#include "Render3D/Common/RenderOverlay.h"
#include "Render3D/Common/RenderTargetCatalog.h"
#include "Render3D/Common/RenderViewportSnapshot.h"
#include "Render3D/Common/RenderViewOutput.h"
#include "Render3D/Common/SceneViewDesc.h"
#include "Render3D/Pipelines/DebugPrimitives.h"
#include "Render3D/Services/RenderDiagnosticsService.h"
#include "RHI/Core/SurfaceId.h"

#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace ya
{

struct IRender;
struct IRenderSurfaceContext;
struct ShaderStorage;
struct ShadowSettings;
struct ImageResource;
struct RenderRuntime;
struct ScreenDrawPipelines;
struct WorldDrawPipelines;
struct RGTopologyDescription;
struct Scene;
struct AppRenderState;
class AppRenderSubsystem;

/// The app's render answers in one facade: a **non-owning** view of what the
/// render subsystem owns (see `AppRenderSubsystem` for the boundary). It holds
/// no render object, creates none, destroys none and arranges no frame -- it
/// answers questions and forwards settings through the state it borrows, which
/// is why everything that means `the app's rendering` can be asked here instead
/// of at the renderer's internals.
class YA_GAME_RUNTIME_API AppRenderServices
{
  public:
    AppRenderServices() = default;
    explicit AppRenderServices(AppRenderSubsystem* subsystem)
        : _subsystem(subsystem)
    {
    }

    void bind(AppRenderSubsystem* subsystem) { _subsystem = subsystem; }

    [[nodiscard]] IRender*                     getRender() const;
    template <typename T>
    [[nodiscard]] T* getRender() const
    {
        return static_cast<T*>(getRender());
    }
    [[nodiscard]] std::shared_ptr<ShaderStorage>         getShaderStorage() const;
    [[nodiscard]] RenderRuntime*                     getRenderRuntime() const;
    /// RenderRuntime-derived: did the previous tick produce content for this Scene?
    /// Answers "will poses sampled here be consumed" for systems that only need
    /// to work for what gets drawn, without a switch that describes a viewport.
    [[nodiscard]] bool                                   wasSceneRenderedLastTick(const Scene* scene) const;
    void                                                 setRenderScale(float scale);
    [[nodiscard]] float                                  getRenderScale() const;
    /// Caller-chosen resolution. Switches the policy to `ExplicitStretch`: the
    /// window keeps its size and the presentation pass stretches this image
    /// onto it. The init seed and a window resize do not come through here.
    void                                                 setRenderResolution(Extent2D resolution);
    /// Init seed. Writes the size and leaves the policy as it is, so a
    /// standalone window stays on `FollowWindow`.
    void                                                 seedRenderResolution(Extent2D resolution);
    /// Editor: the panel is the viewport, so a window resize must not retarget
    /// the host resolution.
    void                                                 holdRenderResolution();
    /// While policy is `FollowWindow`, copy the window drawable size into the
    /// render resolution. A zero extent (minimize) is ignored. No-op otherwise.
    void                                                 adoptWindowClientSize(Extent2D drawableSize);
    void                                                 setPixelDensity(float density);
    [[nodiscard]] float                                  getPixelDensity() const;
    void                                                 setLogicalViewport(const Rect2D& viewport);
    [[nodiscard]] const Rect2D&                          getLogicalViewport() const;
    /// The *requested* resolution. It is what the host viewport's View will be
    /// sized from, so it is the honest answer for reporting and for a
    /// read-modify-write in the control plane. The rectangle actually rendered
    /// last tick is the renderer's published output, not this.
    [[nodiscard]] Extent2D                               getRenderResolution() const;
    [[nodiscard]] ShadowSettings&                        getShadowSettings();
    [[nodiscard]] const ShadowSettings&                  getShadowSettings() const;
    [[nodiscard]] bool                                   isShadowMappingEnabled() const;
    [[nodiscard]] bool                                   isGradingEnabled() const;
    /// The switch that pairs with it, so the caller that asks is the one that
    /// states the answer. See IRenderPipeline::setGradingEnabled for the
    /// safe-point contract.
    void                                                 setGradingEnabled(bool bEnabled);
    [[nodiscard]] const HostRenderSettings&              getHostRenderSettings() const;
    /// The View this app displayed for the frame just recorded, with the
    /// camera it was rendered from. `viewId == 0` means this frame showed none.
    [[nodiscard]] const DisplayedView&                   getDisplayedView() const;

    // === The renderer, named on the app's terms ===
    //
    // The editor is a module on this app, so it reads the renderer through the
    // app instead of through `RenderRuntime`. Two things make that more than
    // a rename. Render settings and strategy identity are answered by the active
    // strategy through `IRenderPipeline` (kind / settings / compiled graph), so
    // a panel states what it wants instead of downcasting into
    // `ForwardRenderPipeline` / `DeferredRenderPipeline`. And the renderer's
    // inspection queries the editor reads (the View images, the render-target
    // catalog, the debug system, RenderDoc state) are named here, which is what
    // keeps them from being the editor's own ideas about renderer internals.

    /// Whether a renderer exists yet. Sections sync on startup paths that run
    /// before the device is up, where "no renderer" is a normal answer to show
    /// as unavailable rather than an assertion failure.
    [[nodiscard]] bool                 hasRenderRuntime() const;

    /// Active strategy identity.
    [[nodiscard]] ERenderPipelineKind  getRenderPipelineKind() const;
    /// The requested strategy when a switch is in flight, else the active one.
    [[nodiscard]] ERenderPipelineKind  getPendingRenderPipelineKind() const;
    void                               setPendingRenderPipelineKind(ERenderPipelineKind kind);
    void                               requestRenderPipelineReload();

    // === Which backend a frame runs on ===
    //
    // The device answers getRenderAPI(); nothing keeps a second copy. A change is only ever
    // *staged* here (requestRenderAPIChange) and applied at a frame boundary by the coordinator,
    // because a switch destroys every device-bound object a frame may already hold.

    /// The backend the running device was created for, or None before one exists.
    [[nodiscard]] ERenderAPI::T getRenderAPI() const;
    /// The backend staged for the next frame boundary, or None when nothing is staged.
    [[nodiscard]] ERenderAPI::T getPendingRenderAPI() const;
    /// The backend the host window presents. A staged switch must match it: the window platform
    /// flags are fixed at creation, so another backend has no surface to present through.
    [[nodiscard]] ERenderAPI::T getWindowRenderAPI() const;
    /// Whether api is worth staging: this build must compile it AND the host window must present it.
    [[nodiscard]] bool          canSwitchRenderAPI(ERenderAPI::T api) const;
    /// Stage api for the next frame boundary. Returns false when the request was refused (this
    /// build does not compile it, or the host window cannot present it); never applies anything and
    /// never costs the caller the running device. Naming the running backend cancels a staged change.
    bool                        requestRenderAPIChange(ERenderAPI::T api);
    /// The active strategy's settings: the pending ones when a request is in
    /// flight, so a settings panel shows what it asked for rather than the state
    /// it is being changed from.
    [[nodiscard]] RenderPipelineSettings getRenderPipelineSettings() const;
    void                                 setRenderPipelineSettings(const RenderPipelineSettings& settings);
    /// The graphs this submission compiled, one per recorded family; null when
    /// nothing was recorded yet. A pointer because "no graph" is a real answer.
    [[nodiscard]] const std::vector<RGTopologyDescription>* getFrameGraphTopologies() const;

    /// The View this app displayed, as the frame that was just recorded left
    /// it: the app's arrangement (see `DisplayedView`), not a renderer
    /// opinion. Null when this frame showed no View, which is an answer -- the
    /// caller decides what to show instead (the editor sizes its 2D canvas from
    /// its own panel rect, the host from its window).
    [[nodiscard]] const RenderViewOutput* getDisplayedViewOutput() const;
    /// Which View that is, by id. Zero when this frame showed none.
    [[nodiscard]] SceneViewId          getDisplayedViewId() const;
    /// The OS window this app presents through, resolved from the binding the
    /// app wrote at init (`AppRenderState::hostSurfaceId`). The renderer keeps
    /// every window's surface in one registry and privileges none of them, so
    /// "the window this app shows its image in" is the app's answer, and
    /// everything that means "the window I show" asks here. When a frame can
    /// present more than one window this becomes the per-display-root query
    /// (plan AB4-2d) and callers stop changing one by one. Null before the
    /// device exists or when the bound surface is gone.
    [[nodiscard]] IRenderSurfaceContext* getHostSurface() const;
    /// Which surface that is, in the device's registry. Callers that hand the
    /// surface to something which files state per window (the frame plan's
    /// present target) pass the id alongside it, so the identity survives a
    /// window being closed and reopened.
    [[nodiscard]] SurfaceId             getHostSurfaceId() const;
    [[nodiscard]] EFormat::T           getViewDepthFormat() const;
    /// The active strategy's postprocess output format: what a host pass that
    /// draws onto the View's display image has to be built for. Undefined before
    /// any strategy exists, which a caller has to handle anyway.
    [[nodiscard]] EFormat::T           getPostprocessColorFormat() const;
    /// The device's screen / world draw pipeline caches, for a host that records
    /// its own passes with them (the editor's viewport compose and chrome). They
    /// are device-lifetime GPU pipeline objects, not a service with policy: the
    /// app names them here so a module never has to know the renderer object.
    [[nodiscard]] ScreenDrawPipelines* getScreenDrawPipelines() const;
    [[nodiscard]] WorldDrawPipelines*  getWorldDrawPipelines() const;
    /// Whether the automation RenderDoc capture has reached a terminal state.
    /// A query, not a service reference: the panel state and this answer are the
    /// two things a caller outside the renderer needs.
    [[nodiscard]] bool                 isRenderDocCaptureTerminal() const;
    [[nodiscard]] const RenderViewOutput* getViewOutput(SceneViewId viewId) const;
    /// The images and handles the editor's viewport shows for the displayed
    /// View, in the form its compositor consumes.
    [[nodiscard]] RenderViewportSnapshot buildViewportSnapshot(Scene* inspectScene) const;
    /// Ask the next recorded frame to export `viewId`'s transient debug targets
    /// and to publish that View's debug catalog. The inspector looks at one View,
    /// so the request names it; stating it before the frame is recorded is what
    /// lets the graph leave every other View's transients unexported.
    void requestDebugExports(SceneViewId viewId, bool bRequested);

    /// The render-target catalog, assembled here at the app from the
    /// renderer's published data: the presentation entry from the surface the
    /// app names, plus the active strategy's per-View entries. The renderer
    /// publishes both and assembles no panel views.
    [[nodiscard]] RenderTargetCatalog  buildRenderTargetCatalog() const;
    void                               requestRenderTargetFormat(const RenderTargetFormatCommand& command);
    /// The debug-primitives panel's settings, as the snapshot/request pair the
    /// section edits through. A service reference would let a panel reach the
    /// whole debug system; these two answers are all it needs.
    [[nodiscard]] DebugPrimitives::SettingsSnapshot getDebugRenderSettings() const;
    void               requestDebugRenderSettings(const DebugPrimitives::SettingsSnapshot& settings);
    /// The diagnostics panel's answer, as a value (see
    /// `RenderDiagnosticsService::RenderDocPanelState`), plus the four capture
    /// commands the panel's controls map onto. Commands are requests: without
    /// a capture context they are no-ops, and the snapshot says so.
    [[nodiscard]] RenderDiagnosticsService::RenderDocPanelState getRenderDocPanelState() const;
    void               requestRenderDocCaptureEnabled(bool bEnabled);
    void               requestRenderDocHUDVisible(bool bVisible);
    void               requestRenderDocCaptureNextFrame();
    void               requestRenderDocCaptureAfterFrames(uint32_t frameCount);

  private:
    /// The host's render state, borrowed from the subsystem that owns it. Every
    /// answer below goes through the owner (or through `state()`), so the facade
    /// never holds a render object of its own.
    [[nodiscard]] AppRenderState& state() const;

    AppRenderSubsystem* _subsystem = nullptr;
};

} // namespace ya
