#include "GameRuntime/Render/AppRenderCoordinator.h"
#include "GameRuntime/IRuntimeModule.h"

#include "Render3D/Common/FrameRecordExtensions.h"
#include "GUI/Widgets/UIFrameSnapshot.h"
#include "Render3D/Common/RenderFrameInputs.h"
#include "Render3D/Common/RecordedFrame.h"
#include "Render3D/RenderRuntime.h"
#include "RHI/Core/CommandBuffer.h"
#include "RHI/Core/RenderSurfaceContext.h"
#include "RHI/Core/SurfaceId.h"

#include <gtest/gtest.h>

#include <concepts>
#include <cstdint>
#include <memory>
#include <type_traits>
#include <vector>

namespace ya
{
namespace
{

// The shape checks are concepts on a type parameter rather than plain
// requires-expressions on `RenderRuntime`: only a dependent expression turns
// "this member is missing" (or unreachable) into an unsatisfied constraint
// instead of a compile error in the test itself.
template <typename Device>
concept RecordsAWholeFrame = requires(Device& device, const RenderPlan& plan) { device.record(plan); };

template <typename Context>
concept RecordsWithAnExplicitHostStageArg =
    requires(Context& context, const RenderPlan& plan, IFrameRecordExtensions* extensions,
             const UIFrameSnapshot* uiSnapshot) {
        context.record(plan, extensions, uiSnapshot);
    };

template <typename Device>
concept PublishesFamilyResults = requires(Device& device, uint32_t flight) {
    device.publishFamilyResult(flight, ViewFamilyRenderResult{});
};

template <typename Device>
concept LooksUpAPresentTargetWithoutBuildingOne = requires(Device& device, IRenderSurfaceContext& surface) {
    device.findSurfacePresentation(surface);
};

/// A module contributes CONTENT, never a submission. A hook that receives the
/// frame's `FFrameSubmission` would put the frame's submit back in a module's
/// hands -- which is what AB4-2d removes: the application collects the windows it
/// presents through, acquires each, records each and submits once.
template <typename Module>
concept MayAddToTheFramesSubmission =
    requires(Module& module, App& app, float dt, FFrameSubmission& submission) {
        module.recordExtraSurfaces(app, dt, submission);
    };

template <typename Module>
concept DeclaresTheWindowsItPresentsThrough =
    requires(Module& module, App& app, std::vector<FPresentableSurface>& out) {
        module.declarePresentableSurfaces(app, out);
    };

template <typename Module>
concept RecordsContentForAnAcquiredWindow =
    requires(Module& module, App& app, float dt, const FPresentableSurface& surface, int32_t imageIndex) {
        { module.recordSurfaceContent(app, dt, surface, imageIndex) } -> std::same_as<CommandBuffer*>;
    };

/// The windows a frame presents through are declared by the application from what
/// its modules report, and the content inside them is recorded for the token the
/// application acquired. Neither half mentions a submission: that is the shape
/// this pins (the old `recordExtraSurfaces(..., FFrameSubmission&)` hook is gone).
TEST(AppRenderCoordinatorTest, ModulesDeclareWindowsAndRecordContentButNeverASubmission)
{
    static_assert(!MayAddToTheFramesSubmission<IRuntimeModule>,
                  "a module must not add to the frame's submission: acquire/submit/present are the application's");
    static_assert(DeclaresTheWindowsItPresentsThrough<IRuntimeModule>);
    static_assert(RecordsContentForAnAcquiredWindow<IRuntimeModule>);
}

/// The whole-frame entry point is the application's. If someone re-adds a
/// renderer-side one, this stops compiling -- which is the point: a renderer
/// that can record a whole frame is a renderer that owns the frame's
/// arrangement (which surface presents, which View is the display root).
TEST(AppRenderCoordinatorTest, TheFrameEntryPointIsTheApplicationsNotTheRenderers)
{
    static_assert(!RecordsAWholeFrame<RenderRuntime>,
                  "RenderRuntime must not offer a whole-frame record(): that is the application's order");
    static_assert(std::is_same_v<decltype(std::declval<AppRenderCoordinator&>().record(
                                      std::declval<const RenderPlan&>(),
                                      std::declval<IFrameRecordExtensions*>(),
                                      std::declval<const UIFrameSnapshot*>())),
                                  RecordedFrame>);
    // The plan is values; the host's record stages ride on the call, not on it.
    static_assert(RecordsWithAnExplicitHostStageArg<AppRenderCoordinator>);
}

/// The steps that order is written with are the renderer's, but each is a real
/// action rather than a nested whole-frame call: the application can name the
/// surface it presents through, prepare, open the flight, record the families,
/// keep what must outlive the submit, close, and seal. This pins that exact
/// seam -- making any of these private again breaks the application's order at
/// compile time, and a `record()`-shaped wrapper would show up as the missing
/// steps here.
TEST(AppRenderCoordinatorTest, TheApplicationsOrderIsWrittenWithTheRenderersOwnSteps)
{
    using Device = RenderRuntime;

    static_assert(requires(Device& device, const RenderPlan& plan) { device.prepareFrameRecord(plan); });
    static_assert(requires(Device& device, const RenderPlan& plan) {
        { device.beginFrameCommandBuffer(plan, std::declval<std::shared_ptr<CommandBuffer>&>()) } -> std::same_as<bool>;
    });
    static_assert(requires(Device& device, const RenderPlan& plan) { device.recordViewFamilies(plan); });
    static_assert(requires(Device& device) { device.endFrameCommandBuffer(static_cast<CommandBuffer*>(nullptr)); });
    static_assert(requires(Device& device) {
        { device.sealFrame(0u, static_cast<CommandBuffer*>(nullptr)) } -> std::same_as<RecordedFrame>;
    });
    // The surface is named by id: filing this frame's present target under the
    // window's identity (not its address) is what keeps a reopened window out of
    // the previous window's imported images.
    static_assert(requires(Device& device, SurfaceId id, IRenderSurfaceContext& surface) {
        device.acquireSurfacePresentation(id, surface);
    });
    static_assert(requires(Device& device) { device.getLiveSubmission(0u); });
    static_assert(!PublishesFamilyResults<RenderRuntime>,
                  "publishing is the family-recording step's own business, not a host step");
    static_assert(!LooksUpAPresentTargetWithoutBuildingOne<RenderRuntime>,
                  "looking a present target up without being willing to build one is not a host step");
}

/// The gate itself: a plan with no acquired present opens no recording at all.
/// The host then adds nothing for that surface, so the renderer must not have
/// left a half-open submission behind for that flight.
TEST(AppRenderCoordinatorTest, APlanWithoutAnAcquiredPresentOpensNoRecording)
{
    RenderRuntime    device;
    AppRenderCoordinator context{device};

    const RecordedFrame recorded = context.record(RenderPlan{}, nullptr, nullptr);

    EXPECT_FALSE(recorded.valid());
    EXPECT_EQ(recorded.commandBuffer, nullptr);
    EXPECT_EQ(device.getLiveSubmission(0), nullptr);
}
/// The frame boundary is where a staged switch is decided, and the decision is taken BEFORE any
/// present target or recording is touched. A switch destroys the device every device-bound object
/// of this frame names, so the applying frame records NOTHING -- the skip is the cost of the
/// switch, not a side effect.
///
/// This pins the branch that runs first, without a device: while a frame is open the apply step
/// refuses and the request stays staged, so the coordinator must not treat "asked" as "applied".
/// The applying half needs a real device (it tears one down and builds another), which needs a
/// host window -- that part is window-level and is not covered here.
TEST(AppRenderCoordinatorTest, AStagedSwitchIsDecidedAtTheFrameHeadAndOnlyAppliesAtTheBoundary)
{
    RenderRuntime        device;
    AppRenderCoordinator context{device};
    device.currentRenderAPI = ERenderAPI::Vulkan;
    device.setWindowRenderAPI(ERenderAPI::Vulkan);

    // A request the gates refuse never becomes pending, so no frame is ever skipped for it.
    device.requestAPIChange(ERenderAPI::OpenGL);
    EXPECT_FALSE(device.hasPendingAPIChange()) << "a refused request must not look staged";
    const RecordedFrame unskipped = context.record(RenderPlan{}, nullptr, nullptr);
    EXPECT_FALSE(unskipped.valid());
    EXPECT_EQ(device.getLiveSubmission(0), nullptr) << "no skip path may leave a submission open";

    // The apply step is a second gate, not a rubber stamp: a request staged by any means still has
    // to pass the window pairing when the boundary arrives. This runtime has no device, so nothing
    // is torn down -- which is exactly why the refusal has to be asserted here rather than the
    // device rebuild (that half needs a host window; see the window-level note in the commit).
    device._pendingRenderAPI = ERenderAPI::OpenGL;
    ASSERT_TRUE(device.hasPendingAPIChange()) << "precondition: a request is staged";
    EXPECT_FALSE(device.applyPendingAPISwitchNow()) << "this window presents Vulkan, not OpenGL";
    EXPECT_EQ(device.getRenderAPI(), ERenderAPI::Vulkan) << "a refused apply keeps the running backend";
    EXPECT_FALSE(device.hasPendingAPIChange()) << "the gate drops the request instead of retrying forever";
}

/// The skip's own guard: `record()` consults the apply step before it acquires anything, so a frame
/// that the boundary refuses must still leave no recording open. Deleting the skip would make this
/// test's subject vanish, which is why it asserts the frame's shape rather than only the backend.
TEST(AppRenderCoordinatorTest, TheFrameHeadDecisionRunsBeforeAnyRecordingIsOpened)
{
    RenderRuntime        device;
    AppRenderCoordinator context{device};

    // Nothing staged: the frame proceeds to its own gate (no acquired present) and records nothing.
    EXPECT_FALSE(device.hasPendingAPIChange());
    const RecordedFrame recorded = context.record(RenderPlan{}, nullptr, nullptr);
    EXPECT_FALSE(recorded.valid());
    EXPECT_FALSE(recorded.bSkippedForBackendSwitch)
        << "a frame that produced nothing for its own reasons was not skipped by a switch";
    EXPECT_EQ(device.getLiveSubmission(0), nullptr);
}


/// The skip is a rule, and it is asserted as one: an APPLIED switch means this frame records
/// nothing. Delete the skip and this case fails, which is the point -- the backend changing is not
/// the same fact as the frame being skipped, and a test that only watched the backend would stay
/// green while a frame got recorded against a destroyed device.
TEST(AppRenderCoordinatorTest, AnAppliedSwitchMeansTheFrameIsSkipped)
{
    EXPECT_TRUE(AppRenderCoordinator::decideForAppliedSwitch(/*bSwitchApplied=*/true).bSkipFrame)
        << "an applied switch must skip the frame: its device-bound state is gone";
    EXPECT_FALSE(AppRenderCoordinator::decideForAppliedSwitch(/*bSwitchApplied=*/false).bSkipFrame)
        << "a frame nothing was applied for must record normally";
}

/// The rule is wired to the runtime's answer rather than to a constant: a request this window
/// cannot present is refused, so no frame is ever skipped for it.
TEST(AppRenderCoordinatorTest, ARefusedSwitchCostsNoFrame)
{
    RenderRuntime device;
    device.currentRenderAPI = ERenderAPI::Vulkan;
    device.setWindowRenderAPI(ERenderAPI::Vulkan);
    device._pendingRenderAPI = ERenderAPI::OpenGL;
    EXPECT_FALSE(AppRenderCoordinator::decideAtFrameHead(device).bSkipFrame)
        << "a switch this window cannot present must not cost a frame";

    RenderRuntime clean;
    EXPECT_FALSE(AppRenderCoordinator::decideAtFrameHead(clean).bSkipFrame);
}


/// The three answers a backend request can get, stated as the rule each one follows. `staged` is
/// the only one that means the next frame runs elsewhere, which is exactly why the RPC and the
/// panel must distinguish it from `cancelled` -- a user who cannot tell them apart believes a
/// click changed the backend when it only re-named the one already running.
TEST(AppRenderCoordinatorTest, OnlyAStagedRequestMeansTheNextFrameRunsElsewhere)
{
    RenderRuntime device;
    device.currentRenderAPI = ERenderAPI::Vulkan;

    // The window presents the target and the target is not running: this is the one request that
    // stages, and it is the one the frame head then acts on.
    device.setWindowRenderAPI(ERenderAPI::OpenGL);
    device.requestAPIChange(ERenderAPI::OpenGL);
    if (IRender::isRenderAPIAvailable(ERenderAPI::OpenGL)) {
        EXPECT_TRUE(device.hasPendingAPIChange()) << "a presentable target must stage";
        EXPECT_EQ(device.getPendingRenderAPI(), ERenderAPI::OpenGL);
        EXPECT_EQ(device.getRenderAPI(), ERenderAPI::Vulkan) << "staging must not change what runs";
    }

    // Naming the running backend cancels instead of staging: no frame is skipped for it.
    RenderRuntime same;
    same.currentRenderAPI = ERenderAPI::Vulkan;
    same.setWindowRenderAPI(ERenderAPI::Vulkan);
    same.requestAPIChange(ERenderAPI::Vulkan);
    EXPECT_FALSE(same.hasPendingAPIChange()) << "naming the running backend is a cancel, not a switch";
}

} // namespace
} // namespace ya
