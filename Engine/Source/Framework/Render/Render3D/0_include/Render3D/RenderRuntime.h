#pragma once

#include "Core/Base.h"

#include "RHI/Core/DescriptorSet.h"
#include "RHI/Core/Pipeline.h"
#include "Graph/RenderGraphExecutor.h"
#include "RHI/Render.h"
#include "RHI/Shader.h"
#include "RHI/Shader/ShaderHotReload.h"
#include "Render3D/Common/IRenderPipeline.h"
#include "Render3D/Common/RenderFrameInputs.h"
#include "Render3D/Common/RecordedFrame.h"
#include "Render3D/Common/FrameRecording.h"
#include "Render3D/Common/RenderViewOutput.h"
#include "Render3D/Common/ViewTargetStore.h"
#include "Render3D/Common/PostProcessingState.h"
#include "Render3D/Common/HostClockState.h"
#include "Render3D/Services/EnvironmentLightingResultProvider.h"
#include "Render3D/Common/RenderTargetCatalog.h"
#include "Render3D/Common/RenderViewportSnapshot.h"
#include "Render3D/Debug/ViewportDebugCatalogBuilder.h"
#include "Render3D/Services/OffscreenTaskService.h"
#include "Render2D/ScreenDraw.h"
#include "Render3D/WorldDraw.h"
#include "Render3D/Services/RenderPipelineController.h"
#include "Render3D/Services/SurfacePresentation.h"
#include "Render3D/Services/RenderDiagnosticsService.h"
#include "Render3D/Services/RenderSharedResourceProvider.h"
#include "Render3D/Services/GameplayResourceBinding.h"
#include "Render3D/EnvironmentLighting/EnvironmentLightingProcessor.h"
#include "Render3D/Terrain/TerrainProcessor.h"
#include "Render3D/Common/SceneSkinningCache.h"

#include <functional>
#include <glm/glm.hpp>
#include <memory>
#include <optional>
#include <span>

namespace ya
{

struct IRenderRuntimeHostServices;
struct IOffscreenTaskScheduler;
struct SceneManager;
struct Scene;
struct EnvironmentLightingProcessor;
struct ForwardRenderPipeline;
struct Texture;
struct ImageResource;
struct ImageResource;
struct BasicPostprocessing;
struct DeferredRenderPipeline;
struct Sampler;
struct EnvironmentLightingComponent;
struct ViewRenderData;
struct RenderViewSceneResources;
struct DebugRenderSystem;
struct Node;
struct SceneSnapshot;
struct SceneViewTask;

/// Device-lifetime backend, persistent renderer services, fence-safe mutations,
/// and the steps one frame's recording is made of. It owns the machinery, not
/// the arrangement: the *order* a product frame is recorded in -- which surface
/// this frame presents through, which View is the display root, how the plan's
/// composed Views become insets on it, and where the host's own stages sit -- is
/// the application's, in `GameRuntime/Render/AppRenderCoordinator`. Nothing on
/// this object answers "which Views does this frame render" or "which window
/// does it present"; the plan carries those and the application reads them.
/// Does not own the backend's swapchain and does not locate the active Scene;
/// every View binds its own Scene, and the recording steps accept only a
/// `RenderPlan` built from an `ExtractedSceneRender`, so a plan whose Scene
/// content was never extracted cannot be recorded.
struct YA_RENDER_3D_API RenderRuntime
{
    using ERenderPipeline = RenderPipelineController::ERenderPipeline;

    struct InitDesc
    {
        IRenderRuntimeHostServices*       hostServices = nullptr;
        IOffscreenTaskScheduler*          offscreenScheduler = nullptr;
        const HostClockState*    clockState = nullptr;
        EnvironmentLightingResultProvider environmentLightingProvider;
        /// The window the host created for this device's startup surface. The
        /// host owns it -- visibility, chrome, icon and title policy never
        /// reach this layer; the device only binds a surface to what it is
        /// handed. Non-null today: the backend's queue plan is chosen from the
        /// windows the device must present to, so an offscreen-only device is
        /// a capability change the backend does not offer yet.
        INativeWindow*           startupWindow = nullptr;
        /// The backend the host created `startupWindow` for, and therefore the
        /// one it can present through: the window's platform flags
        /// (SDL_WINDOW_VULKAN / SDL_WINDOW_OPENGL) are fixed at creation and
        /// cannot be retargeted afterwards. Vulkan is the product default; a
        /// host that builds a GL window has to say so here, because nothing
        /// downstream can infer it from the window object.
        ERenderAPI::T            renderAPI = ERenderAPI::Vulkan;
        /// Seed for the first pipeline build, before any View has declared a
        /// size (see _initialViewExtent). A fact the host states, not the
        /// window's size by definition.
        Extent2D                 initialViewExtent{};
        /// The pipeline the first build makes. Unset keeps the backend's tier: a compatible backend
        /// (GL: no SSBO, no compute, no push-constant stage) starts on forward, everything else on
        /// deferred. Stating it at init is the point -- a switch staged for a later frame cannot
        /// reach a pipeline that already refused to build.
        std::optional<ERenderPipelineKind> renderPipeline;
        bool        bEnableRenderDoc      = false;
        std::string renderDocDllPath;
        std::string renderDocCaptureOutputDir;
        /// Recompiles a shader module whose file was edited, and lets the pipeline that drew with
        /// it rebuild on its next frame. A development tool like bEnableRenderDoc, and off by
        /// default for the same reason: it watches the shader tree on every frame, which shipping
        /// code has no edits to justify.
        bool        bEnableShaderHotReload = false;
    };

    IRenderRuntimeHostServices* _hostServices = nullptr;
    IOffscreenTaskScheduler*    _offscreenScheduler = nullptr;
    const HostClockState* _clockState = nullptr;
    EnvironmentLightingResultProvider _environmentLightingProvider;
    std::unique_ptr<GameplayResourceBinding>       _gameplayResourceBinding;
    std::unique_ptr<EnvironmentLightingProcessor>  _environmentLightingProcessor;
    std::unique_ptr<TerrainProcessor>              _terrainProcessor;

    ut::StackDeleter _deleter;

    IRender*                                     _render = nullptr;
    /// The window this device was created for (a startup surface). Kept so
    /// window-addressed questions -- a capture target, a diagnostic label -- can
    /// name their window instead of asking the device which surface it
    /// "is" (it has a set, and privileges none of them).
    INativeWindow*                               _startupWindow = nullptr;
    OffscreenTaskService                         _offscreen{};
    std::vector<std::shared_ptr<CommandBuffer>> _commandBuffers;
    FrameRecordingPool                         _submissions;
    ViewTargetStore                              _viewTargets;
    std::vector<RGTopologyDescription>           _frameGraphTopologies;
    std::shared_ptr<ShaderStorage>               _shaderStorage = nullptr;
    /// Owns the shader tree while bEnableShaderHotReload is on. Declared after the storage so that
    /// member teardown also releases it first; the _deleter pushes in initShaderSystems say the same
    /// thing for the device-rebuild path.
    std::unique_ptr<ShaderHotReload>             _shaderHotReload = nullptr;

    /// The backend this renderer's frame runs on: the DEVICE's answer (set
    /// from `IRender::getAPI()` when the device is created), never a literal
    /// the runtime keeps alongside it.
    ERenderAPI::T  currentRenderAPI      = ERenderAPI::None;
    /// A backend change staged for the next frame boundary. Nothing reads it
    /// to decide what to record: it is consumed only by
    /// `applyPendingAPISwitchNow()`, which the host calls before it takes any
    /// device-derived pointer for a frame.
    ERenderAPI::T  _pendingRenderAPI     = ERenderAPI::None;
    /// The backend the host's startup window was created for (see
    /// `InitDesc::renderAPI`). Fixed for the window's lifetime.
    ERenderAPI::T  _windowRenderAPI      = ERenderAPI::None;
    /// The init description the device was built from, so a switch can rebuild
    /// the same services with one field changed.
    InitDesc       _savedInitDesc{};

    RenderSharedResourceProvider  _sharedResourceProvider{};
    /// Scene skinning palette buffers, one flight ring per Scene. Resolved per
    /// View before recording (see resolveViewSceneResources) so graph imports
    /// stay pointer-stable while the Scene content is unchanged.
    SceneSkinningCache            _skinningCache{};
    RenderDiagnosticsService     _diagnostics{};
    RenderPipelineController          _pipelineCoordinator{};
    ScreenDrawPipelines          _screenDrawPipelines{};
    WorldDrawPipelines           _worldDrawPipelines{};
    /// One per OS-window present target this renderer has recorded for. Built
    /// on demand from the surface a `SurfaceDisplayPlan` entry names, and torn
    /// down with the device, so a second window is a second entry here, not a
    /// second renderer. Every present destination a frame names must have one:
    /// the plan carries the surfaces, one entry each, and this table is how a
    /// named surface's images and its format-specific write pass are found.
    std::vector<std::unique_ptr<SurfacePresentation>> _surfacePresentations;
    /// The size a pipeline is built with before any View has declared one.
    /// Seeded once from the create-info window size; never a "current View
    /// rect" -- each View's size is that View's own declaration, and the view
    /// resources recorded for it are keyed by that View's identity.
    Extent2D                     _initialViewExtent{};

    /// Cached inspector catalog, rebuilt only when its digest changes. The
    /// snapshot is logically const, so this cache is too -- the state belongs to
    /// the presentation, not to frame execution.
    mutable ViewportDebugCatalogCache _viewportDebugCache{};
    /// This frame's debug-export request: which View the inspector is looking
    /// at, or empty when nobody is looking. A frame input, not renderer state: it
    /// is stated before the frame is recorded because the graph builder has to
    /// know it, resolved into each View's recording input at record time, and the
    /// snapshot reads the same value back so a panel cannot describe exports the
    /// graph did not make.
    std::optional<SceneViewId>        _debugExportView{};
    /// The request already reported as unmatched, so a stale View id does not
    /// re-log every tick the panel stays open.
    std::optional<SceneViewId>        _reportedUnmatchedDebugExport{};

    /// False when the device cannot back the selected tier (or could not be created): the run
    /// states its tier at startup, and a tier the device cannot encode must not reach a frame.
    [[nodiscard]] bool init(const InitDesc& desc);
    void shutdown(bool bRenderAlreadyIdle = false);

    /// Resolve the Scene-keyed GPU bindings one View's passes bind (skybox /
    /// IBL descriptor sets, derived resources and the skinning buffer). Called
    /// per View before recording starts, so a pass reads its own View's scene
    /// resources instead of asking this owner which Scene is current. Not
    /// const: binding a Scene's skybox/IBL descriptor set updates the cached
    /// binding for that set, and resolving the skinning buffer uploads this
    /// flight's palette bytes on content change.
    void resolveViewSceneResources(const SceneViewTask*                          task,
                                   const std::shared_ptr<const SceneSnapshot>&   snapshot,
                                   RenderViewSceneResources&                     out,
                                   uint32_t                                      flightSlot);
    /// Prepare the derived processors for exactly this frame's Scenes, then
    /// rewrite the IBL sets those Scenes asked for. The Scene set is the
    /// tick's declaration: a Scene it does not name has its derived state
    /// dropped.
    void prepareDerivedState(std::span<Scene* const> scenes, float dt);

    void resetSkyboxPool();
    void resetEnvironmentLightingPool();

    [[nodiscard]] IRender*                       getRender() const { return _render; }
    [[nodiscard]] std::shared_ptr<ShaderStorage> getShaderStorage() const { return _shaderStorage; }

    // === Which backend a frame runs on ===
    //
    // The device answers it (the runtime never keeps a second copy of that
    // fact), and it can only change at a frame boundary: a switch destroys
    // every surface, swapchain and pipeline the previous device owned, so a
    // pointer or SurfaceId taken earlier in the same frame would name
    // something that no longer exists. `requestAPIChange` only stages;
    // `applyPendingAPISwitchNow` is the single application point.

    [[nodiscard]] ERenderAPI::T getRenderAPI() const { return currentRenderAPI; }
    [[nodiscard]] ERenderAPI::T getPendingRenderAPI() const { return _pendingRenderAPI; }
    [[nodiscard]] bool          hasPendingAPIChange() const
    {
        return _pendingRenderAPI != ERenderAPI::None && _pendingRenderAPI != currentRenderAPI;
    }
    /// The backend the host's window presents. A frame's device and this have
    /// to agree -- the window's platform flags were fixed when the host built
    /// it -- so a staged switch to a different backend is refused until the
    /// host rebuilds the window and says so with `setWindowRenderAPI`.
    [[nodiscard]] ERenderAPI::T getWindowRenderAPI() const { return _windowRenderAPI; }
    void                        setWindowRenderAPI(ERenderAPI::T api) { _windowRenderAPI = api; }
    /// Whether a request for `api` is worth staging: this build must be able
    /// to create the device AND the host's window must already present it.
    [[nodiscard]] bool canSwitchRenderAPI(ERenderAPI::T api) const;
    /// Stage a backend change for the next frame boundary. Never applies it,
    /// and never costs the caller the running device.
    void requestAPIChange(ERenderAPI::T api);
    /// Apply a staged change at the frame boundary and report whether one was
    /// applied. The host calls this at the very top of a frame, before it
    /// takes any device-derived pointer. Returns false and keeps the request
    /// staged while a frame is being recorded: a backend does not change
    /// inside a frame.
    [[nodiscard]] bool applyPendingAPISwitchNow();
    /// Whether any flight holds a recording in progress right now. This is the
    /// fact that decides whether the frame boundary has been reached.
    [[nodiscard]] bool hasOpenFrameRecording() const;
    /// The current device's context for the host's startup window, or null.
    /// Surface contexts belong to the device -- a switch destroys them with it
    /// -- so a host that keeps one across frames asks again after a switch.
    [[nodiscard]] IRenderSurfaceContext* startupSurfaceContext() const;
    [[nodiscard]] IRenderPipeline*               getActivePipeline() const;
    [[nodiscard]] uint64_t                       getHostTick() const;
    [[nodiscard]] double                         getElapsedTimeSeconds() const;
    [[nodiscard]] EnvironmentLightingProcessor*  getEnvironmentLightingProcessor() const;
    [[nodiscard]] bool                           isShadowMappingEnabled() const;
    [[nodiscard]] OffscreenTaskService&          getOffscreenTaskService() { return _offscreen; }
    [[nodiscard]] TerrainProcessor*               getTerrainProcessor() const { return _terrainProcessor.get(); }
    [[nodiscard]] const OffscreenTaskService&    getOffscreenTaskService() const { return _offscreen; }
    [[nodiscard]] RenderDiagnosticsService&      getDiagnosticsService() { return _diagnostics; }
    [[nodiscard]] const RenderDiagnosticsService& getDiagnosticsService() const { return _diagnostics; }

    /// This surface's image for the index it acquired. The surface is a
    /// parameter because "the window's image" is only meaningful for a named
    /// window -- with more than one surface, an unnamed getter would have to
    /// pick one and call it the current one.
    [[nodiscard]] std::shared_ptr<ImageResource> getPresentationImageShared(
        IRenderSurfaceContext& surface) const;
    /// The recording in progress for `flightSlot`, or null when that flight is
    /// not recording. The mutable overload exists because recording *into* a
    /// flight is a step the host performs: a surface pass takes the recording as
    /// a `FrameRecording&` (see `SurfacePresentation::recordDisplayCompose`) and
    /// the resources a host lifts while recording are kept alive through it.
    /// Which flight that is comes from the plan, so this answers a fact rather
    /// than choosing a recording.
    [[nodiscard]] FrameRecording* getLiveSubmission(uint32_t flightSlot)
    {
        return _submissions.get(flightSlot);
    }
    [[nodiscard]] const FrameRecording* getLiveSubmission(uint32_t flightSlot) const
    {
        return _submissions.get(flightSlot);
    }
    /// One View's output from one flight, or null when that flight published no
    /// such View.
    ///
    /// Both the View and the flight are parameters because the renderer has no
    /// opinion about which View matters: it publishes every View's output and
    /// names none of them "the current one". `flightSlot` is the value
    /// `RecordedFrame` handed back, so a reader that recorded the frame has it.
    [[nodiscard]] const RenderViewOutput* getViewOutput(uint32_t flightSlot, SceneViewId viewId) const;
    /// Producer-driven View lifecycle: register when a producer attaches,
    /// unregister when it is removed. See ViewTargetStore for the exact
    /// lifetime contract.
    void registerSceneView(SceneViewKey key);
    void unregisterSceneView(SceneViewKey key);
    /// The image a surface pass may put on a window for this View, together with
    /// the fact its format cannot carry: which transfer function its values
    /// already have. A View with no output, or one whose display image is only
    /// its raw colour, comes back as an invalid image or as `Linear`.
    [[nodiscard]] FSurfaceImage surfaceImageFor(const RenderViewOutput* output) const;
    [[nodiscard]] bool     isGradingEnabled() const;
    /// Switch grading on the active strategy. The strategy decides what that
    /// means for its own post-process state; this device forwards the answer to
    /// it, so a caller states the switch instead of reaching into the private
    /// pipeline coordinator and poking that pipeline's stage.
    void                   setGradingEnabled(bool bEnabled);
    /// Switch the active strategy's debug overlay (a `ForwardViewAuxPasses::EDebugMode`
    /// value; 0 is none) and answer what it currently draws. Forwarding through the
    /// strategy is what keeps a deferred pipeline -- which has no such pass -- from
    /// being reached by a downcast that would have to be guarded at every call site.
    void                   setDebugMode(int mode);
    [[nodiscard]] int      getDebugMode() const;
    [[nodiscard]] ScreenDrawPipelines& screenDrawPipelines() { return _screenDrawPipelines; }
    [[nodiscard]] WorldDrawPipelines&  worldDrawPipelines() { return _worldDrawPipelines; }
    [[nodiscard]] ERenderPipeline getRenderPipeline() const { return _pipelineCoordinator.getRenderPipeline(); }
    [[nodiscard]] ERenderPipeline getPendingRenderPipeline() const { return _pipelineCoordinator.getPendingRenderPipeline(); }
    void setPendingRenderPipeline(ERenderPipeline renderPipeline) { _pipelineCoordinator.setPendingRenderPipeline(renderPipeline); }
    void requestActivePipelineReload() { _pipelineCoordinator.requestActivePipelineReload(); }

    /// Which strategy is active, and the settings it reads. Both are answered by
    /// the strategy itself through `IRenderPipeline`, so a caller that wants to
    /// display or change render settings does not have to downcast into
    /// `ForwardRenderPipeline` / `DeferredRenderPipeline` to find out what it is
    /// looking at. `resolveActivePipelineSettings` is the pending value when a
    /// request is in flight, which is what a settings panel needs to show.
    [[nodiscard]] ERenderPipeline          resolveActivePipelineKind() const;
    [[nodiscard]] RenderPipelineSettings   resolveActivePipelineSettings() const;
    void                                   requestActivePipelineSettings(const RenderPipelineSettings& settings);
    /// The compiled graph of the last recorded frame, or null when no pipeline
    /// has recorded one.
    /// The graphs this submission compiled, one entry per recorded family.
    /// Cleared when the flight begins a new submission; consumers read the
    /// frame's family list, never a single family posing as the whole frame.
    [[nodiscard]] const std::vector<RGTopologyDescription>& getFrameGraphTopologies() const;

    [[nodiscard]] stdptr<IDescriptorPool>      getSkyboxDescriptorPool() const { return _sharedResourceProvider.getSkyboxDescriptorPool(); }
    [[nodiscard]] stdptr<IDescriptorSetLayout> getSkyboxDescriptorSetLayout() const { return _sharedResourceProvider.getSkyboxDescriptorSetLayout(); }
    [[nodiscard]] Sampler*                     getSkyboxSampler() const { return _sharedResourceProvider.getSkyboxSampler(); }
    [[nodiscard]] DescriptorSetHandle          getFallbackSkyboxDescriptorSet() const { return _sharedResourceProvider.getFallbackSkyboxDescriptorSet(); }
    [[nodiscard]] DescriptorSetHandle          getSceneSkyboxDescriptorSet(Scene* scene = nullptr);
    [[nodiscard]] stdptr<IDescriptorSetLayout> getEnvironmentLightingDescriptorSetLayout() const { return _sharedResourceProvider.getEnvironmentLightingDescriptorSetLayout(); }
    [[nodiscard]] DescriptorSetHandle          getSceneEnvironmentLightingDescriptorSet(Scene* scene = nullptr);
    [[nodiscard]] EnvironmentLightingSceneResources resolveSceneEnvironmentLightingResources(Scene* scene = nullptr) const;
    [[nodiscard]] DebugRenderSystem&           getDebugRenderSystem() const;

    /// Depth format of the active strategy's View targets. Undefined when no
    /// strategy is built, which is a case the caller has to handle anyway: it
    /// asks this to configure a compose pipeline before any View exists.
    [[nodiscard]] EFormat::T    getViewDepthFormat() const;
    /// The format the runtime UI compose pass writes onto: the active
    /// strategy's postprocess output. Undefined when no strategy is built. The
    /// host prepares its own compose pass from this before recording, so the
    /// renderer does not carry GUI headers to do it itself.
    [[nodiscard]] EFormat::T    getPostprocessColorFormat() const;
    /// The active strategy's published render-target entries. Data publication,
    /// not a panel query: the app assembles the catalog it shows from this plus
    /// the presentation image it names (see `getPresentationImageShared`).
    void appendRenderTargetEntries(RenderTargetCatalog& catalog) const;
    /// The editor's viewport data for one View of one flight: the View's
    /// images plus the pipeline's debug catalogs. Both identities are
    /// parameters -- `viewId == 0` means "this frame showed no View", which is
    /// an answer, and the renderer will not substitute another View's images
    /// for it.
    [[nodiscard]] RenderViewportSnapshot buildViewportSnapshot(uint32_t            flightSlot,
                                                               SceneViewId         viewId,
                                                               Scene*              inspectScene = nullptr) const;
    /// Ask the next recorded frame to export the transient debug targets of
    /// `viewId` and to publish that View's debug catalog.
    ///
    /// The inspector looks at one View, so the request names it: the runtime
    /// resolves it into that View's recording input (nothing else exports) and
    /// the snapshot gates on the same value. `bRequested == false` clears the
    /// request. Stated before the frame is recorded because the graph builder
    /// decides exports while it builds.
    void requestDebugExports(SceneViewId viewId, bool bRequested);
    /// Whether the next recorded frame exports debug targets for `viewId`.
    [[nodiscard]] bool isDebugExportRequestedFor(SceneViewId viewId) const
    {
        return _debugExportView.has_value() && *_debugExportView == viewId;
    }
    [[nodiscard]] bool            isDeferredPipelineActive() const { return _pipelineCoordinator.isDeferredPipelineActive(); }
    void requestRenderTargetFormat(const RenderTargetFormatCommand& command);

    // === The steps one frame's recording is made of ===
    //
    // The *order* these run in is the application's, spelled out once in
    // `GameRuntime/Render/AppRenderCoordinator`: present target, prepare, begin,
    // graphics, insets/UI, view compose, display compose, retain, end, seal.
    // Each function below is the real action of one such step. None of them is a
    // whole-frame entry point, and none of them decides which surface presents,
    // which View is the display root, or what a window shows -- the plan carries
    // those and the application reads them. There is deliberately no
    // `record(plan)`: one would put the product frame's arrangement back inside
    // the renderer.

    /// Everything that mutates pipeline state or prepares GPU resources for this
    /// plan, before the command buffer opens: derived state for each Scene this
    /// plan renders, pending mutations, compose pipeline prep, each View's
    /// Scene-keyed GPU bindings, and
    /// the Game UI compose pipeline when the plan carries a UI snapshot. No
    /// View's geometry is applied here: a View sizes its own resources, and the
    /// plan is what names the Views this frame records.
    void prepareFrameRecord(const RenderPlan& plan);
    /// Opens this plan's flight: begins its command buffer and opens the
    /// submission and the view-output table on it. False when there is nothing to
    /// record (the plan names no presentable surface / flight, or its flight has
    /// no command buffer), which is a legitimate frame the host submits empty.
    bool beginFrameCommandBuffer(const RenderPlan& plan, std::shared_ptr<CommandBuffer>& cmdBuf);
    /// Hands each family of the plan to the active strategy, which records it
    /// into the flight's live submission and publishes its Views' outputs.
    void recordViewFamilies(const RenderPlan& plan);
    /// Close the flight's command buffer and publish the frame's GPU timing.
    void endFrameCommandBuffer(CommandBuffer* cmdBuf);
    /// Publish the just-completed frame's per-pass GPU times into PerfState,
    /// one metric per pass name. The readback is the backend's; this only
    /// copies what it produced.
    void publishPassGpuTimes();
    /// Seal the flight's submission and report the recording's identity: the
    /// command buffer to submit, the fence slot, and the serial. An invalid
    /// result means the recording must not be submitted -- its resources and
    /// finish state are what the fence slot expects.
    [[nodiscard]] RecordedFrame sealFrame(uint32_t flightSlot, CommandBuffer* cmdBuf);
    /// Find or build the present target for the surface `id` names. A safe-point
    /// action: it can construct a pipeline, so it runs before any command is
    /// recorded. Which surface
    /// this frame presents through is not this renderer's question; the plan
    /// answers it, and the id is what the renderer files the answer under -- a
    /// surface pointer alone would attribute a reopened window's address to the
    /// previous window's imported images.
    SurfacePresentation& acquireSurfacePresentation(SurfaceId id, IRenderSurfaceContext& surface);

  private:
    void                   initRuntimeState(const InitDesc& desc);
    void                   initShaderSystems(const InitDesc& desc);
    void                   initDiagnostics(const InitDesc& desc);
    [[nodiscard]] bool     initRenderBackend(const InitDesc& desc);
    void                   initResourceCaches();
    [[nodiscard]] bool     initSharedRenderResources();
    void                   initSurfacePresentations();
    void                   initCommandResources();
    void                   initFrameServices();
    /// Bring up the device and every service that rides on it, in the one
    /// order `init()` and a backend switch both use. False when no device
    /// came back (a backend this build cannot create, or one the driver
    /// refused).
    [[nodiscard]] bool     createDeviceServices(const InitDesc& desc);
    /// Let go of everything that holds a GPU object outside the backend
    /// itself, in the one order that stops each holder from naming the device
    /// after it dies. Shared by `shutdown()` and the switch: a switch is a
    /// teardown plus a rebuild and must not invent a second order. Does not
    /// touch `_render`; the caller destroys the backend afterwards.
    void                   releaseDeviceBoundState();
    void                   shutdownRuntimeServices();
    void                   destroyRenderBackend();

    /// Apply the staged backend change: drain, teardown, rebuild for the new
    /// backend, and restore the old one if that fails. True when the device now
    /// runs on the requested backend.
    [[nodiscard]] bool     applyPendingAPIChange();

    void                   publishFamilyResult(uint32_t flightSlot, ViewFamilyRenderResult result);

    [[nodiscard]] SurfacePresentation* findSurfacePresentation(SurfaceId id) const;
    /// The id this device's registry knows `surface` by, or an invalid id when
    /// the device does not own it (a stand-in surface in a test, or one whose
    /// registration is already gone).
    [[nodiscard]] SurfaceId surfaceIdOf(IRenderSurfaceContext& surface) const;
    /// Drop the present targets whose surface is no longer registered: their
    /// swapchain is gone, so their imported images and write pass describe a
    /// window that does not exist. A safe-point action, like the acquire above
    /// -- and the reason a frame presents through an id rather than an address.
    void reconcileSurfacePresentations();

    void buildViewportDebugCatalog(RenderViewportDebugCatalog& catalog, Scene* inspectScene) const;
    /// Resolve the handles this renderer is willing to expose to the inspector.
    [[nodiscard]] ViewportDebugCatalogInput makeViewportDebugCatalogInput(uint32_t   flightSlot,
                                                                         SceneViewId viewId,
                                                                         Scene*      inspectScene) const;
    /// Resolution points of `makeViewportDebugCatalogInput`, not part of the
    /// renderer's surface: their only consumers are the two functions above, so
    /// they are private until something outside the renderer needs them.
    [[nodiscard]] RenderPipelineDebugOutputCatalog buildPipelineDebugOutputCatalog(uint32_t   flightSlot,
                                                                                  SceneViewId viewId) const;
};

} // namespace ya
