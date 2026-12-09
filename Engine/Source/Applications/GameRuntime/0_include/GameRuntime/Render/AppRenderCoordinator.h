#pragma once

#include "Core/Api.h"
#include "GUI/Widgets/UIFrameSnapshot.h"
#include "RHI/Core/PresentFrame.h"
#include "Render2D/ScreenDraw.h"
#include "Render3D/Common/RenderFrameInputs.h"
#include "Render3D/Common/RecordedFrame.h"

namespace ya
{

struct App;
struct RenderRuntime;
struct IFrameRecordExtensions;
class SceneRenderScheduler;
class ExtractedSceneRender;

/// The application's frame render context: the order one product frame runs in.
///
/// `AppRenderCoordinator` is the app's frame flow, not a reusable pipeline: it answers
/// only questions about *this* application's frame: which Views this tick
/// declares, which of them each surface displays, where the host's own stages
/// sit in the record sequence, and when the frame's surface is acquired,
/// submitted and presented.
/// `RenderRuntime` owns the machinery each step is written with and has no
/// opinion about this order -- it exposes the steps, this file spells out the
/// sequence. See `.agent/plan/render-naming-boundary/plan.md`.
///
/// The order, once, in the order it happens (`tick`):
///
///   offscreen pump  → earlier ticks' queued offscreen jobs submitted, previous
///                     tick's offscreen submission finalized
///   flight          → which flight slot this recording uses
///   declare         → every registered producer declares its Views
///   extract         → the sealed plan's Scenes extracted into snapshots
///   prepare         → one camera-dependent packet per View
///   build           → frame facts + the UI snapshot the packet borrows
///   acquire         → the device's frame bookkeeping first, then the frame's
///                     surface acquired; a frame whose surface cannot be
///                     acquired still ran everything above (host policy: skip
///                     the host recording; extra windows may still present)
///   record          → every surface's present target → prepare → begin →
///                     graphics (all View families) → Game UI onto each
///                     displayed View → host view compose → each surface's
///                     display compose → end + seal
///   extras          → each module records its other windows into the same
///                     submission (own command buffers, own sync pairs)
///   submit          → one submitFrame for every acquired surface, then present
///                     each of them
///
/// `record` is that sequence's middle, spelled out on its own because it is
/// what a test pins and a reader traces: the plan is values, the host's own
/// record stages are the explicit call argument.
class YA_GAME_RUNTIME_API AppRenderCoordinator
{
  public:
    /// What the frame head decided about a staged backend switch. Extracted from `record()` so the
    /// decision is assertable without a device: the switch itself needs a real device to tear down
    /// and rebuild (a host window), but "this frame must be skipped" is a rule about the plan, and
    /// a rule that only exists inside a function needing a GPU is a rule nothing tests.
    struct FrameHeadDecision
    {
        /// True when a staged switch was applied and this frame must therefore record nothing.
        bool bSkipFrame = false;
    };

    /// The rule, stated on its own so it is assertable without a device: an APPLIED switch means
    /// this frame records nothing. The apply step itself needs a real device to tear down and
    /// rebuild (a host window), but "applied => skip" is a rule about the frame, and a rule that
    /// only exists inside a GPU path is a rule nothing tests.
    [[nodiscard]] static FrameHeadDecision decideForAppliedSwitch(bool bSwitchApplied);

    /// Ask the runtime to apply any staged backend switch, then turn its answer into the decision
    /// the frame head must act on.
    [[nodiscard]] static FrameHeadDecision decideAtFrameHead(RenderRuntime& runtime);

    AppRenderCoordinator() = default;
    explicit AppRenderCoordinator(RenderRuntime& runtime)
        : _runtime(&runtime)
    {
    }
    ~AppRenderCoordinator();

    AppRenderCoordinator(const AppRenderCoordinator&) = delete;
    AppRenderCoordinator& operator=(const AppRenderCoordinator&) = delete;

    /// The render runtime this frame records through. Bound when the runtime is
    /// created; the coordinator is only meaningful while that runtime lives.
    void bind(RenderRuntime& runtime) { _runtime = &runtime; }

    /// One product frame's render phase, from the offscreen pump to the
    /// modules' own present. `app` is this context's owner; everything the
    /// steps need (scene manager, producers, UI host, render services) is read
    /// off it, and the per-tick state is tick-local, never stored here.
    void tick(App& app, float dt);

    /// The recording step of that order. `extensions` is the host's
    /// contribution at the stages the order defines (view compose, display
    /// compose, capture); null means the host contributes nothing, which is
    /// what a headless or UI-only frame wants. `uiSnapshot` is the app-side
    /// Game UI packet this order composes onto each displayed View's image --
    /// Render3D publishes View outputs and never learns it exists. Both are
    /// call arguments, not plan data: a sealed plan is values.
    ///
    /// The plan's surfaces are iterated in declaration order and none is
    /// privileged: each entry names the surface it is for, its acquired token,
    /// the View it displays and what the window starts from.
    [[nodiscard]] RecordedFrame record(const RenderPlan& plan,
                                       IFrameRecordExtensions* extensions,
                                       const UIFrameSnapshot* uiSnapshot);

  private:
    /// Pre-record prerequisite: waits for the previous tick's offscreen
    /// submission and finalizes it, then records and submits whatever earlier
    /// ticks queued (IBL preprocess, cubemap conversions, terrain rebuilds). A
    /// job submitted here becomes readable on the next pump, which is why this
    /// runs before this tick's View preparation instead of after it.
    void pumpOffscreenTasks(App& app);

    /// Which slot of a per-frame ring this recording may use.
    [[nodiscard]] uint32_t resolveFlightIndex(App& app) const;

    /// Declares this tick's views from every registered producer and submits
    /// each declaration to `scheduler` (which stores a copy of it). The
    /// collector is this step's own storage: nothing downstream refers to it,
    /// so no caller has to keep it alive. The scheduler is a parameter because
    /// it is the tick's own arrangement: `tick` owns it for the duration of
    /// one tick, and this is one of the two steps that write into it.
    void declareViews(App& app, float dt, SceneRenderScheduler& scheduler);

    /// Groups the declarations and extracts Scene content for them. Grouping
    /// and extraction stay separate: seal() reads no ECS, this step does.
    [[nodiscard]] ExtractedSceneRender extractScenes(App& app, SceneRenderScheduler& scheduler);

    /// Pairs this tick's View recordings with their frame data and prepares
    /// one View's camera-dependent packet each. Frame-level constants are not
    /// part of it: they live on the frame packet (see `buildGameRenderFrame`).
    void prepareViews(App& app, ExtractedSceneRender& sceneRender);

    /// One tick's frame facts together with the UI snapshot the packet borrows.
    /// They are built as one value because the packet points into the snapshot:
    /// returning them separately made the caller declare a local before the
    /// call and keep it alive by convention.
    struct TickFrame
    {
        UIFrameSnapshot uiSnapshot{};
        FramePacket     frame{};

        /// The frame facts as built. The UI snapshot is NOT bound into the
        /// packet anymore: it is an explicit argument of the record call
        /// (`Render3D` never learns it exists).
        [[nodiscard]] const FramePacket& boundFrame()
        {
            return frame;
        }
    };

    /// Builds the frame facts the pipelines record from, plus the UI snapshot
    /// they consume instead of the live WidgetTree. The snapshot stays empty on
    /// frames with no Game UI (UI-only frames and the editor's authoring
    /// viewport), which is what the packet reports as "no UI to compose".
    /// `hostSurfaceView` is the View the host surface displays, and it is what
    /// sizes the UI's logical viewport.
    [[nodiscard]] TickFrame buildGameRenderFrame(App&                 app,
                                                 float                dt,
                                                 uint32_t             flightSlot,
                                                 const SceneViewTask* hostSurfaceView);

    /// Which View this app's host surface displays this tick -- the app's own
    /// policy over the tick's declarations (`bDisplayRoot`), not a framework
    /// lookup. Null when no declaration offered one, which is a real answer:
    /// the window then shows the host's own content and no View.
    [[nodiscard]] static const SceneViewTask* resolveHostSurfaceView(const ExtractedSceneRender& sceneRender);

    /// The app's arrangement for this frame: which View the host surface
    /// displays, in which flight its output is published, and the camera it
    /// renders from. Written from the same answer the plan's surface entry
    /// carries -- one decision, two readers -- because the renderer publishes
    /// every View and names none of them "the current one" (see
    /// `DisplayedView`).
    void adoptDisplayedView(App&                 app,
                            const SceneViewTask* hostSurfaceView,
                            uint32_t             flightSlot);

    /// States this tick's frame facts and hands them to `record`. Returns what
    /// the host submits (or an invalid frame when the tick's present was not
    /// acquired).
    [[nodiscard]] RecordedFrame recordFrame(App&                 app,
                                            float                dt,
                                            ExtractedSceneRender sceneRender,
                                            TickFrame&           frame,
                                            const FPresentFrame& presentFrame,
                                            const SceneViewTask* hostSurfaceView);

    /// Create the Game UI recorder against the device's screen pipeline cache.
    /// False when there is nothing to create it against: a device whose cache is
    /// not initialized has no UI path, and `record()` on such a device stays a
    /// legal call that opens no frame.
    [[nodiscard]] bool ensureGameUiRecorder();

    RenderRuntime* _runtime = nullptr;
    ScreenDrawRecorder _gameUiRecorder;
    bool               _bGameUiRecorder = false;
};

} // namespace ya
