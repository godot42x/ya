#pragma once

#include "Render3D/Common/RenderRecordingContext.h"
#include "Render3D/Common/SceneRenderScheduler.h"
#include "Render3D/Common/SceneViewDesc.h"
#include "Render3D/Common/ShadowSettings.h"
#include "RHI/Core/SurfaceId.h"

#include <cstddef>
#include <glm/glm.hpp>
#include <memory>
#include <vector>

namespace ya
{

struct ICommandBuffer;
struct IRenderSurfaceContext;
struct ViewRenderData;
class FrameRecording;
class ViewTargetStore;
struct Scene;

/// Frame-level facts of one recorded host frame.
///
/// This deliberately holds no camera: which Views are drawn, from which
/// cameras and into which outputs is declared by their owners and carried on
/// each View's plan entry (`SceneViewDesc` / `SceneViewTask`) and its
/// prepared data (`ViewRenderData`). A camera packet here would be a second
/// spelling of that, and every consumer would have to ask which View a given
/// field came from.
struct FramePacket
{
    uint32_t flightSlot = 0;
    /// The product tick this frame belongs to (`App::_hostTick`): the app's
    /// clock, the axis UBO `frameIdx` and animations run on. Not a GPU sync
    /// fact and not the device's frame ordinal (`IRender::recordedFrameIndex`)
    /// -- the two counters advance 1:1 in a live window today, but they answer
    /// different questions and diverge the moment rendering is skipped or
    /// headless.
    uint64_t hostTick    = 0;
    float    deltaTime   = 0.0f;
    /// Seconds since the host clock started -- the value the shader-facing
    /// frame UBO carries as `time`. Not the same as `deltaTime`.
    float    elapsedTimeSeconds = 0.0f;

    /// Host render scale for this tick: a View's rect is divided by it to get
    /// the render target extent. One host setting, not a per-View property, so
    /// it stays here next to the frame facts.
    float renderScale = 1.0f;

    const ShadowSettings* shadowSettings = nullptr;
};

/// What a surface's content starts from, when the host declares that surface.
///
/// What the window starts from is a host fact, not something the renderer may
/// infer: an editor authoring View is a display root (`bDisplayRoot`) and is
/// still not what the window shows, because the editor's chrome samples it
/// inside a viewport widget. The host says which of the two this frame is.
enum class ESurfaceBackdrop : uint8_t
{
    /// The window is the View's display image this frame published. The
    /// renderer resolves that image inside `record`, where it exists, together
    /// with the encoding its format cannot express (`FSurfaceImage`).
    ViewDisplayImage,
    /// The host's own passes fill the surface; the surface pass contributes its
    /// clear and nothing else.
    HostContent,
};

/// One surface this frame records a display composition for, and the acquire
/// token that made it writable this frame.
///
/// One surface, one entry. A frame's surfaces are a list, so nothing here
/// privileges the first entry: a caller that wants "the window showing X" reads
/// the entry it means, and there is no index-0 default to fall back on.
///
/// Two questions live here, and neither is derivable from the other: which
/// View's published output this surface displays (`displayViewId`), and whether
/// the window starts from that View's image or from the host's own passes
/// (`backdrop`). The editor answers them differently -- the authoring View is
/// the one its chrome samples, while the chrome fills the window -- so
/// collapsing them into one field would force one of the two shapes onto the
/// other window.
///
/// A later ordered layer list (UI layers, several Views composed into one
/// surface) grows this entry; it is not written today because nothing declares
/// such a layer yet. What is already true is the shape that matters: the frame
/// carries every surface's own display declaration instead of one and a
/// fallback.
struct SurfaceDisplayPlan
{
    IRenderSurfaceContext* surface  = nullptr;
    /// Which surface that is, in the device's registry. The renderer files this
    /// frame's present target under this id, so a window closed and reopened on
    /// the same address is a different surface rather than the previous one's
    /// imported images. The host knows it (it binds windows to surfaces); the
    /// renderer would have to guess it from the pointer.
    SurfaceId              surfaceId{};
    /// This surface's acquired image for this frame, or `< 0` when it is not
    /// presenting (minimized, acquire refused). A token of one acquire, not a
    /// property of the window -- which is why `presents()` is asked per frame.
    int32_t                imageIndex = -1;
    /// The View whose published output this surface displays, or 0 when it
    /// displays no View at all (a window whose content is entirely the host's).
    SceneViewId            displayViewId = 0;
    /// Defaults to the plain path: a host that says nothing gets the window
    /// showing the View. The host's answer is `App::presentsViewDisplayImage`,
    /// which asks the modules whether one of them fills THIS surface -- the
    /// answer belongs to the window, so it is carried per surface rather than
    /// decided once for the frame. See plan
    /// `.agent/plan/display-compose-encoding/plan.md` (F2).
    ESurfaceBackdrop       backdrop = ESurfaceBackdrop::ViewDisplayImage;

    /// Whether this surface takes part in the frame's display composition and
    /// presentation. The acquire/host half owns the answer (`acquirePresentFrame`
    /// before `record`), and the renderer reads it rather than acquiring.
    [[nodiscard]] bool presents() const { return surface != nullptr && imageIndex >= 0; }
};

/// Sealed host frame value consumed by the application's recording order
/// (`AppRenderCoordinator::record`).
/// `sceneRender` owns the extracted plan together with the recordings paired
/// with it, so the Scene a view renders is already on that view's own task.
/// Not an active-Scene query and not swapchain ownership. Immutable data
/// throughout: the host's own record stages are not on the plan -- they are
/// explicit arguments of the record call, so a sealed plan can never grow
/// behavior after it was built.
struct RenderPlan
{
    ExtractedSceneRender sceneRender{};
    FramePacket          frame{};
    /// Every surface this frame records a display composition for, in the order
    /// the host declared them. Empty is a legal frame: its Views still record
    /// and publish (offscreen work), only the display composition is skipped.
    /// The order is the host's declaration order and carries no meaning --
    /// nothing resolves a surface by position.
    std::vector<SurfaceDisplayPlan> surfaces{};
};

/// One Scene family to record into a single graph on the live submission.
struct ViewFamilyRecordContext
{
    ICommandBuffer*                                      cmdBuf     = nullptr;
    /// Frame-level facts for this recording. Each View carries its own camera
    /// on its own recording (`PreparedView.task` / `frameData`).
    const FramePacket*                                   frame      = nullptr;
    FrameRecording*                                    submission = nullptr;
    const SceneRenderPlan*                               plan       = nullptr;
    const SceneViewFamilyPlan*                           family     = nullptr;
    const ViewTargetStore*                               targets    = nullptr;
    /// The family's views, each carrying its own task and therefore its own
    /// Scene; a family exists only for one (Scene, revision, policy).
    std::vector<PreparedView>                      views;
};

/// One View being recorded, plus the frame-level facts it shares with its
/// siblings. Pipelines read matrices and extent from `view` -- the View's own
/// declaration and prepared data -- and the tick/flight/clock facts from
/// `frame`. They never query swapchain or NativeWindow.
struct RenderPipelineFrameContext
{
    ICommandBuffer*    cmdBuf = nullptr;
    const FramePacket* frame  = nullptr;
    FrameRecording*          submission = nullptr;
    RenderViewRecordingContext view{};
    /// The Scene `view` was declared against, taken from that view's task.
    Scene*                     derivedScene = nullptr;
    /// Whether this View's graph exports its transient debug targets because an
    /// inspector asked for *this* View. A per-View frame input (resolved from
    /// the request by the runtime), not a pipeline switch: the graph builder and
    /// the output collection both read this one value, so a View that nobody
    /// inspects neither exports nor publishes debug targets.
    bool                       bDebugExportsRequested = false;
};

} // namespace ya
