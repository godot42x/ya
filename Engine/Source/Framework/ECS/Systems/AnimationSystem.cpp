#include "ECS/Systems/AnimationSystem.h"

#include <atomic>

#include "ECS/Systems/AnimatorComponent.h"
#include "Resource/Core/SkeletonAnimationSampler.h"
#include "Scene/Core/Scene.h"

namespace ya
{
namespace
{
double resolveTicksPerSecond(const SkeletonAnimationClip& clip)
{
    return clip.ticksPerSecond > 0.0 ? clip.ticksPerSecond : 1.0;
}
} // namespace

namespace
{
std::atomic<bool> g_advanceHeld{false};
} // namespace

void SkeletonAnimationSystem::holdAdvance(bool held)
{
    g_advanceHeld.store(held, std::memory_order_relaxed);
}

void SkeletonAnimationSystem::resetClocks(Scene& scene)
{
    scene.getRegistry().view<AnimatorComponent>().each(
        [](AnimatorComponent& animator)
        {
            animator._time = 0.0;
            animator.invalidatePose();
        });
}
void SkeletonAnimationSystem::pinFixedFrame(Scene& scene, double clipSeconds)
{
    scene.getRegistry().view<AnimatorComponent>().each(
        [clipSeconds](AnimatorComponent& animator)
        {
            // A clip's own ticksPerSecond turns timeline seconds into its tick unit,
            // so the caller names a moment on the timeline and each clip lands on
            // the same moment. Wrapping keeps the pose the looping clock used to
            // produce for frames past one clip length.
            const SkeletonAnimationClip* clip = animator.resolveClip();
            const double tps      = clip != nullptr && clip->ticksPerSecond > 0.0 ? clip->ticksPerSecond : 1.0;
            const double duration = clip != nullptr ? clip->duration : 0.0;
            const double raw      = clipSeconds * tps;
            const bool   wasLooping = animator.mode == EAnimatorPlayMode::Loop;
            animator.mode      = EAnimatorPlayMode::FixedFrame;
            animator.fixedTime = wasLooping && duration > 0.0
                                     ? SkeletonAnimationSampler::wrapTime(raw, duration)
                                     : raw;
            animator.invalidatePose();
        });
}

void SkeletonAnimationSystem::onUpdate(float deltaTime)
{
    if (g_advanceHeld.load(std::memory_order_relaxed)) {
        return;
    }
    if (!_sceneProvider) {
        return;
    }

    Scene* scene = _sceneProvider();
    if (!scene) {
        return;
    }

    // Explicit tick policy (bound by the Host): skin poses are only consumed
    // by the world pipeline's skinning palettes; when world rendering is
    // disabled (editor 2D canvas mode) sampling every frame would be pure
    // waste. The pose freezes while the policy says "don't tick".
    if (_tickPolicy && !_tickPolicy()) {
        return;
    }

    auto animatorView = scene->getRegistry().view<AnimatorComponent>();
    animatorView.each([deltaTime](AnimatorComponent& animator)
    {
        if (!animator.resolveSkeleton()) {
            return;
        }
        const SkeletonAnimationClip* clip = animator.resolveClip();
        if (clip == nullptr) {
            return;
        }

        // The playhead policy (Once clamps / Loop wraps / FixedFrame holds) lives
        // on the component as a pure function; the system only moves the clock and
        // samples at the time it returns.
        const double nextTime = AnimatorComponent::advancePlayhead(
            animator._time, animator.mode, animator.playing, animator.fixedTime,
            static_cast<double>(deltaTime), animator.speed, resolveTicksPerSecond(*clip), clip->duration);
        if (nextTime != animator._time) {
            animator._time = nextTime;
            animator.invalidatePose();
        }
        if (!animator.isPoseDirty()) {
            return;
        }

        // Only Loop wraps at sample time; Once/FixedFrame evaluate at a clamped
        // time already, so they sample with loop=false.
        const bool sampleLoop = animator.mode == EAnimatorPlayMode::Loop;
        SkeletonAnimationSampler::samplePose(*animator._skeleton, *clip, animator._time, sampleLoop,
                                             animator._pose);
        animator.markPoseClean();
    });
}

void SkeletonAnimationSystem::setSceneProvider(SceneProvider provider)
{
    _sceneProvider = std::move(provider);
}

void SkeletonAnimationSystem::setTickPolicy(TickPolicy policy)
{
    _tickPolicy = std::move(policy);
}

} // namespace ya
