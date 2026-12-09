#pragma once

#include "Core/Reflection/Reflection.h"
#include "ECS/Component.h"
#include "Resource/Core/SkeletonAssetRef.h"
#include "Resource/Core/SkeletonAnimationSampler.h"

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

namespace ya
{

/// How an animator advances its playhead. `Once` clamps at the clip end and
/// holds the last frame; `Loop` wraps; `FixedFrame` holds a chosen clip time and
/// never advances (a first-class playback state, not an automation-only pin).
enum class EAnimatorPlayMode : uint8_t
{
    Once = 0,
    Loop,
    FixedFrame,
};

/// Playback state for a skinned prefab root. Clips are subassets of the same
/// source model; currentClip names one by label/name, never by index.
struct AnimatorComponent : public IComponent
{
    YA_REFLECT_BEGIN(AnimatorComponent)
    YA_REFLECT_FIELD(skin)
    YA_REFLECT_FIELD(clips)
    YA_REFLECT_FIELD(currentClip)
    YA_REFLECT_FIELD(speed)
    YA_REFLECT_FIELD(mode)
    YA_REFLECT_FIELD(fixedTime)
    YA_REFLECT_FIELD(playing)
    YA_REFLECT_END()

    SkinAssetRef                  skin;
    std::vector<AnimationAssetRef> clips;
    std::string                    currentClip;
    float                          speed = 1.0f;
    EAnimatorPlayMode              mode  = EAnimatorPlayMode::Loop;
    /// Clip time, in ticks, held when `mode == FixedFrame`. Same unit as `_time`
    /// so a consumer never converts; a frame-number view is the editor's.
    double                         fixedTime = 0.0;
    bool                           playing   = true;

    // Runtime-only sampling state. Shared by every skinned child of the
    // instance; never serialized.
    std::shared_ptr<Skeleton>                    _skeleton;
    std::shared_ptr<const SkeletonAnimationClip> _clip;
    SkeletonPose                                 _pose;
    double                                       _time       = 0.0;
    bool                                         _bPoseDirty = true;

    bool resolveSkeleton()
    {
        if (!_skeleton) {
            _skeleton = skin.getShared();
        }
        return _skeleton != nullptr;
    }

    const SkeletonAnimationClip* resolveClip()
    {
        if (!_clip) {
            if (!currentClip.empty()) {
                for (const AnimationAssetRef& ref : clips) {
                    const auto* clip = ref.get();
                    if (clip != nullptr && clip->name == currentClip) {
                        _clip = ref.getShared();
                        break;
                    }
                }
            }
            if (!_clip && !clips.empty()) {
                _clip = clips.front().getShared();
            }
        }
        return _clip.get();
    }

    void invalidatePose() { _bPoseDirty = true; }
    bool isPoseDirty() const { return _bPoseDirty; }
    void markPoseClean() { _bPoseDirty = false; }

    /// Advance the playhead one step and return the clip time (ticks) to sample.
    /// Pure over its inputs -- no asset, no scene -- so a test drives it directly.
    /// `Loop` wraps via SkeletonAnimationSampler::wrapTime; `Once` and `FixedFrame`
    /// clamp at [0, duration], the same time handling the sampler already applies,
    /// so there is one time policy, not three.
    [[nodiscard]] static double advancePlayhead(double            currentTime,
                                                EAnimatorPlayMode mode,
                                                bool              playing,
                                                double            fixedTime,
                                                double            deltaSeconds,
                                                float             speed,
                                                double            ticksPerSecond,
                                                double            duration);
};

inline double AnimatorComponent::advancePlayhead(double            currentTime,
                                                 EAnimatorPlayMode mode,
                                                 bool              playing,
                                                 double            fixedTime,
                                                 double            deltaSeconds,
                                                 float             speed,
                                                 double            ticksPerSecond,
                                                 double            duration)
{
    if (duration <= 0.0) {
        return 0.0;
    }
    if (mode == EAnimatorPlayMode::FixedFrame) {
        // Hold the chosen frame; delta and `playing` do not move it.
        return std::clamp(fixedTime, 0.0, duration);
    }
    if (!playing) {
        return std::clamp(currentTime, 0.0, duration);
    }
    const double advanced = currentTime + deltaSeconds * static_cast<double>(speed) * ticksPerSecond;
    if (mode == EAnimatorPlayMode::Loop) {
        return SkeletonAnimationSampler::wrapTime(advanced, duration);
    }
    return std::clamp(advanced, 0.0, duration); // Once
}

} // namespace ya

YA_REFLECT_ENUM_BEGIN(ya::EAnimatorPlayMode)
YA_REFLECT_ENUM_VALUE(Once)
YA_REFLECT_ENUM_VALUE(Loop)
YA_REFLECT_ENUM_VALUE(FixedFrame)
YA_REFLECT_ENUM_END()
