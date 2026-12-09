#pragma once

#include "Core/Api.h"
#include "Core/System/System.h"

#include <functional>

namespace ya
{

struct Scene;

struct YA_ECS_SYSTEMS_API SkeletonAnimationSystem : public ISystem
{
    using SceneProvider = std::function<Scene*()>;
    using TickPolicy    = std::function<bool()>;

    /// Injected seams (bound by the Host at startup; no App access from here).
    void setSceneProvider(SceneProvider provider);
    void setTickPolicy(TickPolicy policy);

    /// Automation captures hold the animation clock until the scene has settled: the pose a
    /// pinned frame shows must depend on the frame, not on how long the load took.
    static void holdAdvance(bool held);

    /// Zero every animator's clock. Automation calls this the tick the scene settles, so the
    /// pinned frame's pose is `frames * dt` and nothing else, whatever the load cost.
    static void resetClocks(Scene& scene);

    /// Pin every animator to one moment of the timeline as a playback mode
    /// (`FixedFrame`). `clipSeconds` is timeline seconds; each clip converts it to
    /// its own tick unit. The captured pose then depends only on that moment, not
    /// on tick cadence or the tick delta -- the deterministic-capture replacement
    /// for resetClocks.
    static void pinFixedFrame(Scene& scene, double clipSeconds);

    void onUpdate(float deltaTime) override;

  private:
    SceneProvider _sceneProvider;
    TickPolicy    _tickPolicy;
};

} // namespace ya
