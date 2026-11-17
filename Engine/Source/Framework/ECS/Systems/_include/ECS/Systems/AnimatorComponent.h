#pragma once

#include "Core/Reflection/Reflection.h"
#include "ECS/Component.h"
#include "Resource/Core/SkeletonAssetRef.h"
#include "Resource/Core/SkeletonAnimationSampler.h"

#include <string>
#include <vector>

namespace ya
{

/// Playback state for a skinned prefab root. Clips are subassets of the same
/// source model; currentClip names one by label/name, never by index.
struct AnimatorComponent : public IComponent
{
    YA_REFLECT_BEGIN(AnimatorComponent)
    YA_REFLECT_FIELD(skin)
    YA_REFLECT_FIELD(clips)
    YA_REFLECT_FIELD(currentClip)
    YA_REFLECT_FIELD(speed)
    YA_REFLECT_FIELD(loop)
    YA_REFLECT_FIELD(playing)
    YA_REFLECT_END()

    SkinAssetRef                  skin;
    std::vector<AnimationAssetRef> clips;
    std::string                    currentClip;
    float                          speed  = 1.0f;
    bool                           loop   = true;
    bool                           playing = true;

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
};

} // namespace ya
