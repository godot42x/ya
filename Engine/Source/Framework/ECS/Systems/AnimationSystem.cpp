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

        if (animator.playing) {
            animator._time += static_cast<double>(deltaTime) * static_cast<double>(animator.speed) *
                              resolveTicksPerSecond(*clip);
            animator.invalidatePose();
        }
        if (!animator.isPoseDirty()) {
            return;
        }

        SkeletonAnimationSampler::samplePose(*animator._skeleton, *clip, animator._time, animator.loop,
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
