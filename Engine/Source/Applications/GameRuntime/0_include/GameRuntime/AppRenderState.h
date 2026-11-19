#pragma once

#include "Render3D/Common/SceneViewProducer.h"
#include "Render3D/Common/ShadowSettings.h"
#include "Render3D/Stage/IRenderStage.h"
#include "GameRuntime/HostRenderSettings.h"
#include "GameRuntime/DisplayedView.h"
#include "GameRuntime/Render/AppRenderCoordinator.h"
#include "Render3D/Common/RenderOverlay.h"
#include "Render3D/RenderRuntime.h"

#include <memory>
#include <optional>
#include <vector>

namespace ya
{

/// The host's render settings and registrations. It holds no per-tick
/// arrangement: which Views this tick draws is decided inside the tick
/// (`SceneRenderScheduler` lives there), so nothing here is a leftover of the
/// previous tick that a reader has to reason about.
/// It owns no render object either: the render runtime and the frame
/// coordinator are the render subsystem's (see `AppRenderSubsystem` for the naming boundary).
struct AppRenderState
{
    /// The surface this app presents its display root through. Written once at
    /// init, from the window the host created before the device existed; the
    /// renderer keeps every surface in one registry and privileges none, so
    /// "which window this app shows its image in" has to be the app's answer.
    SurfaceId                               hostSurfaceId{};
    ShadowSettings                          shadowSettings = ShadowSettings::fromQuality(EShadowQuality::Medium);
    bool                                    bRenderMirror  = false;
    /// The host's render settings: the clock, and the resolution its viewport
    /// renders at. Settings only -- no camera, no View geometry.
    HostRenderSettings                      hostSettings;
    /// Who may declare views this tick. Registration, not state: a producer that
    /// wants nothing drawn simply declares nothing.
    std::vector<ISceneViewProducer*>        viewProducers;
    /// Scenes whose content the renderer produced in the previous tick. Written
    /// by the render path and read by systems that only need to work for what
    /// gets drawn (SkeletonAnimationSystem), so they stop depending on a switch
    /// that describes a viewport instead of a Scene.
    std::vector<Scene*>                     renderedScenesLastTick;
    /// Which View this frame displayed, in which flight, and that View's
    /// camera. Written once per tick from the plan (see
    /// GameRuntimeTickOrchestrator::tickRender) and read by every consumer
    /// that asks "the image this app displayed" -- the panels, automation
    /// screenshots and the editor's viewport. A future multi-View display
    /// layout is a display-layer decision, not a field on this arrangement
    /// (see DisplayedView).
    DisplayedView                          displayedView{};
};

} // namespace ya
