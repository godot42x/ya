#include "GameRuntime/Render/AppRenderCoordinator.h"

#include "GameRuntime/App.h"
#include "GameRuntime/AppRenderState.h"
#include "GameRuntime/Render/HostSceneExtract.h"
#include "GameRuntime/Render/RenderFrameExtractor.h"

#include "Core/Async/TaskQueue.h"
#include "Core/Log.h"
#include "Core/Math/Math.h"
#include "Core/Profiling/PerfKeys.h"
#include "Core/Profiling/PerfState.h"
#include "Core/Profiling/Profiling.h"
#include "RHI/Core/CommandBuffer.h"
#include "RHI/Core/RenderSurfaceContext.h"
#include "RHI/Core/ImageResource.h"
#include "RHI/Core/Texture.h"
#include "RHI/Render.h"
#include "GUI/Compose/Render2DComposePass.h"
#include "Render/Resources/FontManager.h"
#include "Render3D/Common/FrameRecordExtensions.h"
#include "Render3D/Common/SceneRenderScheduler.h"
#include "Render3D/RenderRuntime.h"
#include "Render3D/Services/RenderDiagnosticsService.h"
#include "Render3D/Services/SurfacePresentation.h"
#include "Scene/Core/Scene.h"
#include "Scene/Runtime/SceneManager.h"

#include <algorithm>
#include <format>
#include <memory>
#include <vector>

namespace ya
{
namespace
{

/// The plan's entry for one View, or null when this tick declares no such View.
/// Which surface displays which View is the host's declaration
/// (`SurfaceDisplayPlan::displayViewId`); this is how the recording resolves
/// that declaration back to the View's plan entry -- the declared geometry the
/// host's stages are sized from. There is deliberately no "the displayed View"
/// lookup: a caller names the View it means.
const SceneViewTask* planTaskForView(const ExtractedSceneRender& sceneRender, SceneViewId viewId)
{
    if (viewId == 0) {
        return nullptr;
    }
    const SceneRenderPlan& plan = sceneRender.plan();
    for (const SceneViewTask& task : plan.viewTasks) {
        if (task.desc.viewId == viewId) {
            return &task;
        }
    }
    return nullptr;
}

} // namespace

AppRenderCoordinator::~AppRenderCoordinator()
{
    _gameUiRecorder.destroy();
}

bool AppRenderCoordinator::ensureGameUiRecorder()
{
    if (_bGameUiRecorder) {
        return true;
    }
    if (!_runtime) {
        return false;
    }

    // The device owns the screen pipeline cache. A device that has not built it
    // has no UI path to record through, and initializing the recorder against an
    // empty cache is not a recoverable state -- so this frame simply carries no
    // UI work (the plan may be one that opens no recording at all).
    ScreenDrawPipelines& pipelines = _runtime->screenDrawPipelines();
    if (pipelines.render() == nullptr) {
        return false;
    }

    _gameUiRecorder.init(pipelines);
    _bGameUiRecorder = true;
    return true;
}

AppRenderCoordinator::FrameHeadDecision AppRenderCoordinator::decideForAppliedSwitch(bool bSwitchApplied)
{
    // A switch that was applied replaced the device every device-bound object of this frame names,
    // so there is nothing valid left to record against: the frame is skipped. This is the whole
    // rule, and it is not advisory.
    return FrameHeadDecision{.bSkipFrame = bSwitchApplied};
}

AppRenderCoordinator::FrameHeadDecision AppRenderCoordinator::decideAtFrameHead(RenderRuntime& runtime)
{
    // Applying the switch is the runtime's job; deciding that the frame must be skipped is this
    // one.
    return decideForAppliedSwitch(runtime.applyPendingAPISwitchNow());
}

RecordedFrame AppRenderCoordinator::record(const RenderPlan& plan,
                                           IFrameRecordExtensions* extensions,
                                           const UIFrameSnapshot* uiSnapshot)
{
    YA_PROFILE_SCOPE("AppRenderCoordinator::record");
    YA_PERF_SCOPE(perf::sample::renderRuntime(), perf::metric::cpuTimeMs(), perf::domain::render());

    YA_CORE_ASSERT(_runtime, "AppRenderCoordinator::record without a render runtime");

    // A staged backend switch is applied at the very first thing a frame does, and the frame that
    // applies it records nothing.
    //
    // A switch replaces the whole device: surface contexts, presentations, pipelines and every
    // per-Scene binding go with the old one. The plan this call receives was built against the old
    // device and the host's own present acquisition already happened before it, so there is no
    // version of "apply mid-frame and carry on" that keeps this frame's state valid -- it would be
    // dangling pointers, not stale values. Skipping this frame is what lets the next one start from
    // state that belongs to the device actually running.
    if (const FrameHeadDecision decision = decideAtFrameHead(*_runtime); decision.bSkipFrame) {
        YA_CORE_INFO("AppRenderCoordinator: backend switch applied; skipping this frame");
        return RecordedFrame{.bSkippedForBackendSwitch = true};
    }

    const uint32_t flightSlot = plan.frame.flightSlot;

    // Present targets first, one per surface this frame presents through: a
    // surface this renderer has never presented through has no images and no
    // write pass yet, and building them is the pre-record section where pipeline
    // construction already happens. Which windows this frame presents is the
    // host's answer, carried per surface on the plan -- there is no default
    // window and no first-entry privilege. A surface that is not presenting this
    // frame (`imageIndex < 0`: minimized, or an acquire that was refused) has no
    // present target built and takes no part in the composition below. A plan
    // with no surface at all is a legal frame: offscreen View work records and
    // publishes exactly the same way.
    std::vector<SurfacePresentation*> presentations(plan.surfaces.size(), nullptr);
    for (size_t index = 0; index < plan.surfaces.size(); ++index) {
        const SurfaceDisplayPlan& surfacePlan = plan.surfaces[index];
        if (!surfacePlan.presents()) {
            continue;
        }
        presentations[index] =
            &_runtime->acquireSurfacePresentation(surfacePlan.surfaceId, *surfacePlan.surface);
    }

    _runtime->prepareFrameRecord(plan);

    // The runtime's own UI compose pass, prepared before recording begins: the
    // packet that goes onto the display RT after the world graph. This is a
    // host call now -- the editor's compose kinds are the editor's pipelines
    // and it prepares them itself, so the renderer carries no GUI headers for
    // either. The format is the active strategy's postprocess output, asked
    // after `prepareFrameRecord` applied any pending pipeline switch.
    if (ensureGameUiRecorder()) {
        _gameUiRecorder.prepare(_runtime->getPostprocessColorFormat(), EFormat::Undefined);
    }

    std::shared_ptr<CommandBuffer> cmdBuf;
    if (!_runtime->beginFrameCommandBuffer(plan, cmdBuf)) {
        return {};
    }

    {
        YA_PERF_SCOPE(perf::sample::renderWorld(), perf::metric::cpuTimeMs(), perf::domain::render());
        if (!plan.sceneRender.empty()) {
            _runtime->recordViewFamilies(plan);
        }
    }

    FrameRecording* submission = _runtime->getLiveSubmission(flightSlot);

    // The host's UI stage lands on the image of the View a surface displays, so
    // it runs once per displayed View rather than once per surface: two windows
    // showing one View share that composed image (the renderer records the View
    // once and both display layers read it), and a View no surface displays gets
    // no host content. The logical viewport is that View's own declared geometry
    // rather than a host camera copy, and it is resolved from the surface entry
    // that names the View -- the renderer names none of them "the current one".
    // Skipped when the world image isn't built yet (first frame) or the tick has
    // no Game UI.
    if (uiSnapshot) {
        std::vector<SceneViewId> composedViews;
        for (const SurfaceDisplayPlan& surfacePlan : plan.surfaces) {
            if (!surfacePlan.presents() || surfacePlan.displayViewId == 0) {
                continue;
            }
            if (std::find(composedViews.begin(), composedViews.end(), surfacePlan.displayViewId) !=
                composedViews.end()) {
                continue;
            }
            const RenderViewOutput* output =
                _runtime->getViewOutput(flightSlot, surfacePlan.displayViewId);
            if (!output) {
                continue;
            }
            const SceneViewTask* task = planTaskForView(plan.sceneRender, surfacePlan.displayViewId);
            composedViews.push_back(surfacePlan.displayViewId);
            recordRender2DComposePass(cmdBuf.get(),
                                      *output->displayImage(),
                                      uiSnapshot,
                                      FRender2DComposePassDesc{
                                          .kind = ERender2DComposePassKind::RuntimeUIComposite,
                                          .logicalExtent = task ? task->output.extent : Extent2D{},
                                      },
                                      _gameUiRecorder);
        }
    }
    // The host's own view compose is an application stage, not a surface's: it
    // is the same call for every window this frame records (see
    // IFrameRecordExtensions), and it runs before the surface composition below
    // so a display layer reads a finished View image.
    if (extensions) {
        extensions->recordViewCompose(*cmdBuf, plan.frame.deltaTime);
    }

    // Display composition: one per acquired surface, each reading the View its
    // own entry names. What the window starts from is that entry's declaration
    // -- the View's image, or only the pass clear when the host's own content
    // fills the surface (the editor's chrome). The image written is the entry's
    // acquired token, the same answer the submission's sync pair came from,
    // never a swapchain query at record time.
    for (size_t index = 0; index < plan.surfaces.size(); ++index) {
        SurfacePresentation* presentation = presentations[index];
        if (!presentation || !submission) {
            continue;
        }
        const SurfaceDisplayPlan& surfacePlan = plan.surfaces[index];
        const RenderViewOutput*   output      = surfacePlan.displayViewId != 0
                                                    ? _runtime->getViewOutput(flightSlot, surfacePlan.displayViewId)
                                                    : nullptr;
        presentation->recordDisplayCompose(
            surfacePlan.backdrop == ESurfaceBackdrop::ViewDisplayImage ? _runtime->surfaceImageFor(output)
                                                                      : FSurfaceImage{},
            *submission,
            plan.frame.deltaTime,
            extensions,
            cmdBuf.get(),
            surfacePlan.imageIndex);
    }

    _runtime->endFrameCommandBuffer(cmdBuf.get());
    return _runtime->sealFrame(flightSlot, cmdBuf.get());
}

void AppRenderCoordinator::tick(App& app, float dt)
{
    YA_PROFILE_SCOPE("Render/Frame");
    // The context is created with the device and destroyed before it, so this
    // is the same question as "is there a renderer this tick" -- and the
    // orchestrator has already answered it before calling.
    YA_CORE_ASSERT(_runtime, "AppRenderCoordinator::tick without a render runtime");
    RenderRuntime* device = _runtime;

    auto& diagnostics = device->getDiagnosticsService();
    diagnostics.onFrameBegin();

    struct DiagnosticsGuard
    {
        RenderDiagnosticsService* diagnostics = nullptr;

        ~DiagnosticsGuard()
        {
            if (diagnostics) {
                diagnostics->onFrameEnd();
            }
        }
    } diagnosticsGuard{.diagnostics = &diagnostics};

    // The one call that makes the previous paragraph true. It used to be
    // inlined here while `pumpOffscreenTasks` called only itself, so the named
    // step existed in the header and as an infinite recursion, and the real
    // call was anonymous. One step, one body, one call site.
    pumpOffscreenTasks(app);

    const uint32_t flightSlot = resolveFlightIndex(app);

    // This tick's declaration collector and the plan sealed from it. It is a
    // local, not frame state: `beginTick -> submit -> seal` describes one
    // tick's arrangement, so its lifetime is this scope, and a scheduler that
    // outlived the tick could only hold declarations the tick already resolved.
    SceneRenderScheduler sceneScheduler;
    sceneScheduler.beginTick(App::_hostTick);

    declareViews(app, dt, sceneScheduler);
    ExtractedSceneRender sceneRender = extractScenes(app, sceneScheduler);
    prepareViews(app, sceneRender);

    // Which View this app's host surface displays: the app's own policy, read
    // once per tick and then written into both places that need it -- the frame
    // plan's surface entry (what the host records a composition for) and the
    // app's arrangement (DisplayedView, which the host stages and the editor's
    // panels read after the recording). The plan offers no "the display root"
    // lookup, so this is a decision rather than a fallback.
    const SceneViewTask* hostSurfaceView = resolveHostSurfaceView(sceneRender);

    TickFrame gameFrame = buildGameRenderFrame(app, dt, flightSlot, hostSurfaceView);
    adoptDisplayedView(app, hostSurfaceView, flightSlot);

    IRender* render = device->getRender();

    // The windows this frame presents through, collected before anything is
    // acquired: the surface this app bound at init, plus whatever the modules
    // declare. Acquire, record and present are this application's calls for
    // every window -- that is what keeps a window from running a frame loop of
    // its own, and it is why the set exists before the first acquire.
    std::vector<FPresentableSurface> presentable;
    if (IRenderSurfaceContext* hostSurface = app.getRenderServices().getHostSurface()) {
        presentable.push_back(FPresentableSurface{.id      = app.getRenderServices().getHostSurfaceId(),
                                                  .surface = hostSurface});
    }
    app.collectModuleSurfaces(presentable);

    // Frame bookkeeping first, acquire second. The wait that retires the
    // previous frame's GPU work (and frees the flight slot, the transient
    // buffers and every window's acquire semaphore for reuse) is the DEVICE's,
    // and it has to happen before this frame starts acquiring images -- the
    // acquire reuses the semaphore the previous frame's submission waited on.
    // It runs on every frame the app reaches this point, including one whose
    // surfaces are unpresentable (minimized) or whose acquire fails: that is
    // exactly the frame where nothing else would retire the resources this
    // tick drops.
    if (render) {
        YA_PROFILE_SCOPE("Render/BeginRecordedFrame");
        render->beginRecordedFrame();
    }

    // One acquire per window, in the order the app collected them. A window
    // whose acquire is refused (minimized, out of date) leaves its index at -1
    // and contributes nothing to this frame's submission; it does not take the
    // others down with it.
    std::vector<FPresentFrame> acquired(presentable.size());
    {
        YA_PERF_SCOPE(perf::sample::renderBegin(), perf::metric::cpuTimeMs(), perf::domain::render());
        YA_PROFILE_SCOPE("Render/AcquirePresent");
        for (size_t index = 0; index < presentable.size(); ++index) {
            acquired[index].surface = presentable[index].surface;
            (void)acquirePresentFrame(acquired[index]);
        }
    }

    // Host policy, not a renderer rule: when the host window shows nothing (no
    // surface, or acquire refused), no consumer reads its Views this frame, so
    // that recording is skipped. Other windows of this tick still record into
    // the same submission. The renderer itself records a present-less plan fine.
    FFrameSubmission submission;
    // Lives through the submit below: the command-buffer handle it names is
    // what that submission queues.
    RecordedFrame recorded;
    // The host surface is the first entry the app collected, so its acquired
    // token is index 0 -- kept as a named index rather than assumed, because a
    // frame whose host surface is missing has no host entry at all.
    const bool bHasHost = !presentable.empty() && presentable[0].id.valid();
    if (bHasHost && acquired[0].acquired()) {
        recorded = recordFrame(app, dt, std::move(sceneRender), gameFrame, acquired[0], hostSurfaceView);
        std::vector<void*> commands;
        if (recorded.valid()) {
            commands.push_back(recorded.commandBuffer->getHandle());
        }
        (void)submission.add(acquired[0], std::move(commands));
        // The record→submit boundary's one-line identity: which device ring
        // slot this recording used. The flight rotation is invisible unless
        // someone prints it -- M4's original finding (flight=0 forever) came
        // from exactly this line.
        // YA_CORE_TRACE("Submit tick {}: flight={} token={}",
        //               app.getHostTick(),
        //               recorded.flightSlot,
        //               recorded.frameToken);
    }
    else if (bHasHost) {
        (void)submission.add(acquired[0], {});
    }

    // The windows the modules declared: each records its own content for the
    // image this frame acquired, into a command buffer the one submission below
    // carries. The token is read before add() consumes the frame, so the module
    // records for the same image the submission waits on and presents.
    {
        YA_PROFILE_SCOPE("Render/ModuleSurfaces");
        for (size_t index = 0; index < presentable.size(); ++index) {
            if (bHasHost && index == 0) {
                continue;
            }
            FPresentFrame& frame = acquired[index];
            if (!frame.acquired()) {
                (void)submission.add(frame, {});
                continue;
            }
            const int32_t imageIndex = frame.imageIndex;
            CommandBuffer* cmdBuf = app.recordModuleSurfaceContent(dt, presentable[index], imageIndex);
            std::vector<void*> commands;
            if (cmdBuf) {
                commands.push_back(cmdBuf->getHandle());
            }
            (void)submission.add(frame, std::move(commands));
        }
    }
    if (render) {
        YA_PERF_SCOPE(perf::sample::renderSubmit(), perf::metric::cpuTimeMs(), perf::domain::render());
        YA_PROFILE_SCOPE("Render/SubmitPresent");
        (void)submission.submitAndPresent(*render);
    }
}

/// The app's arrangement for this frame: which View it displays, in which
/// flight its output is published, and the camera it renders from. Written
/// once, from the plan -- before the recording below reads it, because the
/// editor's compose and chrome stages run *inside* the recording. The renderer
/// never learns it: it publishes every View and names none of them "the
/// current one". Which declaration is the displayed one comes from the same
/// structural predicate the plan uses for its display root, so a well-known
/// view id here would be a second definition that can disagree with it.
void AppRenderCoordinator::adoptDisplayedView(App&                 app,
                                              const SceneViewTask* hostSurfaceView,
                                              uint32_t             flightSlot)
{
    app.renderState().displayedView = DisplayedView{
        .viewId      = hostSurfaceView ? hostSurfaceView->desc.viewId : 0,
        .flightSlot = flightSlot,
        .view        = hostSurfaceView ? hostSurfaceView->desc.view : glm::mat4(1.0f),
        .projection  = hostSurfaceView ? hostSurfaceView->desc.projection : glm::mat4(1.0f),
        .cameraPos   = hostSurfaceView ? hostSurfaceView->desc.cameraPos : glm::vec3(0.0f),
    };
}

/// Which View this app's host surface displays this tick.
///
/// The app's policy, written where the app's arrangement is written: a
/// declaration whose owner offers it to a display (`bDisplayRoot`) is a
/// candidate, and the first such declaration in plan order is the one the host
/// surface takes. That ordering is this app's rule, not a framework fallback --
/// with one display root per window the framework cannot answer it, and a
/// well-known view id here would be a second definition that can disagree with
/// the declarations. Null (no declaration offered) is a real answer: the host
/// surface then displays no View, and the host's own content is all the window
/// has.
const SceneViewTask* AppRenderCoordinator::resolveHostSurfaceView(const ExtractedSceneRender& sceneRender)
{
    const SceneRenderPlan& plan = sceneRender.plan();
    for (const SceneViewTask& task : plan.viewTasks) {
        if (task.desc.bDisplayRoot) {
            return &task;
        }
    }
    return nullptr;
}

void AppRenderCoordinator::pumpOffscreenTasks(App& app)
{
    YA_PROFILE_SCOPE("Render/PumpOffscreenTasks");
    // Pre-record prerequisite. Named as a step because it is one: the derived
    // resources this tick's Views bind were produced by offscreen jobs queued on
    // earlier ticks, and reading them before their fence has been waited on is a
    // use-before-ready, not a slower frame.
    _runtime->getOffscreenTaskService().tick(app.getTaskManager());
}

uint32_t AppRenderCoordinator::resolveFlightIndex(App& app) const
{
    auto* render = app.getRenderServices().getRender();
    if (!render) {
        return 0;
    }

    // Which slot of the DEVICE's per-frame ring this recording may use: a pure
    // function of the device frame ordinal. The ring size is the device's
    // (`framesInFlight`); `MAX_FLIGHTS_IN_FLIGHT` is only that ring's table
    // capacity, asserted to fit in RenderDefines.h -- there is no second ring
    // to stay in sync with. Today the device keeps one frame in flight, so this
    // is constant 0: a ring of size 1, not a bug. Per-surface rings (acquire
    // slots) and swapchain image indices live on the surfaces and never enter
    // this function.
    return static_cast<uint32_t>(render->recordedFrameIndex() % render->framesInFlight());
}

void AppRenderCoordinator::declareViews(App& app, float dt, SceneRenderScheduler& scheduler)
{
    YA_PROFILE_SCOPE("Render/DeclareViews");
    const HostRenderSettings& hostSettings = app.renderState().hostSettings;

    // Declare this tick's views. Every owner declares its own (the game
    // viewport, the editor's authoring viewport, the camera preview), so a view
    // exists exactly because somebody asked for it: no layer has to flip a
    // global switch to hide a view another layer declared.
    SceneViewCollector collector;
    auto* scene = app._sceneManager ? app._sceneManager->getActiveScene() : nullptr;
    const float viewDensity = hostSettings.resolutionPolicy == EHostResolutionPolicy::ExplicitStretch
                                  ? 1.0f
                                  : (hostSettings.pixelDensity > 0.0f ? hostSettings.pixelDensity : 1.0f);
    const SceneViewCollectContext collectContext{
        .activeScene      = scene,
        .renderResolution = hostSettings.renderResolution,
        .pixelDensity     = viewDensity,
        .hostTick         = App::_hostTick,
        .deltaTime        = dt,
    };
    for (ISceneViewProducer* producer : app.renderState().viewProducers) {
        if (producer) {
            producer->collectSceneViews(collectContext, collector);
        }
    }

    // submit() stores a copy, so from here on the declarations live in the
    // scheduler's frame and this collector has no readers.
    for (const SceneViewDesc& view : collector.views()) {
        (void)scheduler.submit(view);
    }

    // This step declares and submits, and adopts nothing: which of these Views
    // this app displays, and its camera, is read off the sealed plan once in
    // tick (see the displayedView assignment there). Adopting it here meant
    // two writers for one fact, and a reader had to know which of them had run.
}

ExtractedSceneRender AppRenderCoordinator::extractScenes(App& app, SceneRenderScheduler& scheduler)
{
    YA_PROFILE_SCOPE("Render/ExtractScenes");
    // Extraction is its own step: seal() only grouped the declarations, so
    // Scene/ECS content is read here and nowhere earlier.
    ExtractedSceneRender sceneRender =
        extractHostSceneSnapshots(scheduler.seal(), _runtime->getTerrainProcessor());

    // Animation policy input: poses are consumed by the world pipeline, so the
    // honest question is "did the renderer produce content for this Scene", not
    // "is some viewport's world switch on". One tick of lag by construction --
    // systems run before views are declared.
    app.renderState().renderedScenesLastTick = renderedScenes(sceneRender.plan());
    return sceneRender;
}

void AppRenderCoordinator::prepareViews(App& app, ExtractedSceneRender& sceneRender)
{
    sceneRender.pairViewFrames();
    if (sceneRender.empty()) {
        return;
    }

    YA_PERF_SCOPE(perf::sample::renderExtract(), perf::metric::cpuTimeMs(), perf::domain::render());
    YA_PROFILE_SCOPE("Render/PrepareViews");
    for (const PreparedView& recording : sceneRender.views()) {
        const SceneViewTask& task      = *recording.task;
        const SceneViewDesc&     desc      = task.desc;
        ViewRenderData&         frameData = *recording.frameData;
        RenderFrameExtractor::prepareView(
            RenderFrameExtractor::ViewPrepareInput{
                .view = desc.view,
                .projection = desc.projection,
                .viewProjection = desc.viewProjection(),
                .cameraPos = desc.cameraPos,
                .fovYRadians = desc.fovYRadians,
                .bOrthographic = desc.bOrthographic,
                .viewExtent = Extent2D::fromVec2(desc.outputRect.extent),
                .viewOwner = desc.viewOwner,
                .viewFeatures = desc.features,
                .shadowSettings = &app.getRenderServices().getShadowSettings(),
            },
            sceneRender.snapshotFor(task),
            frameData);
    }
}

AppRenderCoordinator::TickFrame AppRenderCoordinator::buildGameRenderFrame(
    App&                 app,
    float                dt,
    uint32_t             flightSlot,
    const SceneViewTask* hostSurfaceView)
{
    YA_PROFILE_SCOPE("Render/BuildGameFrame");
    const HostRenderSettings& hostSettings = app.renderState().hostSettings;

    TickFrame tickFrame;
    // Frame-level only: which cameras draw and where their outputs go is on
    // each View's declaration and prepared data. The host contributes the
    // tick's clock and its render scale.
    tickFrame.frame = FramePacket{
        .flightSlot    = flightSlot,
        // The app's clock, not the device's frame ordinal: the UBO `frameIdx`
        // and animations run on the product tick axis.
        .hostTick      = App::_hostTick,
        .deltaTime     = dt,
        // The shader-facing frame UBO's `time`, one answer per frame -- it used
        // to be copied onto every View's prepared data as well.
        .elapsedTimeSeconds = hostSettings.clock.elapsedTimeMS / 1000.0f,
        .renderScale = hostSettings.renderScale,
        .shadowSettings = &app.getRenderServices().getShadowSettings(),
    };

    // Game UI: build the immutable frame snapshot BEFORE the RenderGraph.
    // Command recording consumes only this packet; the live WidgetTree is
    // never touched while recording. Runtime/simulation only (standalone game
    // and PIE); the editor's 3D authoring viewport has no game UI.
    //
    // The UI is composed onto the displayed View, so its logical viewport
    // is that View's declared rect. Deriving it from the plan rather than from a
    // host copy is what makes PIE correct: there the displayed View is the
    // editor's authoring panel, not the game's render resolution. A tick that
    // declares no displayed View presents no Game UI, so the tree keeps the size
    // it was last presented at instead of being resized to a target that does
    // not exist.
    const Scene* scene = app._sceneManager ? app._sceneManager->getActiveScene() : nullptr;
    bool bGameUiSnapshot = false;
    if ((app.isRuntimeMode() || app.isSimulationMode()) && scene && hostSurfaceView) {
        if (auto* gameUIHost = app.getGameUIHost()) {
            const float density =
                hostSurfaceView->desc.pixelDensity > 0.0f ? hostSurfaceView->desc.pixelDensity : 1.0f;
            gameUIHost->setPresentation(hostSurfaceView->desc.outputRect, glm::vec2(density));
            // Lay out and paint only. The tree was advanced in the logic
            // tick's UI step (GameRuntimeTickOrchestrator::tickUILogic), so no
            // UI logic runs while the frame is being built.
            tickFrame.uiSnapshot = gameUIHost->buildSnapshot();
            bGameUiSnapshot = true;
        }
    }

    // Paint only queues missing glyphs. Rasterizing them here, before
    // beginRecordedFrame, is the same safe point GUIAppHost uses. Without
    // it a Latin face keeps drawing CJK as '?'. A capture invalidates text
    // metrics, so the game UI snapshot is built once more and this frame
    // already wraps on the real advances.
    if (IRender* render = _runtime->getRender()) {
        FontManager::get()->flushPendingGlyphs(*render);
        const bool bNewGlyphs = FontManager::get()->consumeNewGlyphCapture();
        if (bGameUiSnapshot && bNewGlyphs) {
            if (GameUIHost* gameUIHost = app.getGameUIHost()) {
                tickFrame.uiSnapshot = gameUIHost->buildSnapshot();
            }
        }
    }
    return tickFrame;
}

RecordedFrame AppRenderCoordinator::recordFrame(App&                 app,
                                                float                dt,
                                                ExtractedSceneRender sceneRender,
                                                TickFrame&           frame,
                                                const FPresentFrame& presentFrame,
                                                const SceneViewTask* hostSurfaceView)
{
    (void)dt;
    // The recording order is the application's and lives in this context; this
    // step only states this frame's facts, so the sequence stays readable in
    // one place instead of being assembled here and re-decided there. The app
    // is the record-stage contributor, passed as an explicit call argument --
    // the plan stays values.
    //
    // One entry, because this app presents one surface: the window the host
    // bound at init. The entry carries that surface's whole answer -- which one
    // it is (id, not address), its acquired token, the View it displays, and
    // what the window starts from -- so a second window is a second entry here
    // rather than a second record path. Only an acquired frame is recorded,
    // which is app policy: nothing consumes this app's Views when its window is
    // unpresentable, and the renderer no longer imposes that.
    std::vector<SurfaceDisplayPlan> surfaces;
    if (presentFrame.surface) {
        surfaces.push_back(SurfaceDisplayPlan{
            .surface    = presentFrame.surface,
            // The app's own binding, carried so the renderer files this frame's
            // present target under the window's identity rather than its
            // address (see SurfaceDisplayPlan::surfaceId).
            .surfaceId  = app.getRenderServices().getHostSurfaceId(),
            .imageIndex = presentFrame.imageIndex,
            // What this window shows, said by the host instead of inferred by
            // the renderer from the Views it recorded. Zero is the honest "no
            // View": the window is the host's alone.
            .displayViewId = hostSurfaceView ? hostSurfaceView->desc.viewId : 0,
            // And whether the window starts from that View's image or from the
            // host's own passes. The module that fills the surface (the editor
            // chrome) is what answers; a standalone runtime has none, so the
            // window is the View.
            .backdrop   = app.presentsViewDisplayImage(*presentFrame.surface) ? ESurfaceBackdrop::ViewDisplayImage
                                                                             : ESurfaceBackdrop::HostContent,
        });
    }
    return record(RenderPlan{
        .sceneRender = std::move(sceneRender),
        .frame = frame.boundFrame(),
        .surfaces = std::move(surfaces),
    },
    /* extensions = */ &app,
    &frame.uiSnapshot);
}

} // namespace ya
