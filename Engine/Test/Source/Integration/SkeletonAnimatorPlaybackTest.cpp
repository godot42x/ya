#include "ECS/Systems/AnimatorComponent.h"
#include "ECS/Systems/AnimationSystem.h"
#include "Resource/Core/SkeletonAnimationSampler.h"
#include "Scene/Core/Scene.h"

#include "Core/Reflection/DeferredInitializer.h"
#include "ECS/ComponentJson.h"
#include "ECS/ECSRegistry.h"

#include <nlohmann/json.hpp>

#include <gtest/gtest.h>
#include <glm/gtc/quaternion.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <cstring>
#include <memory>
#include <vector>

namespace ya
{
namespace
{

constexpr double kDuration = 10.0;

Skeleton makeSkeleton()
{
    Skeleton skeleton;
    skeleton.nodes = {
        SkeletonNodeInfo{.name = "root", .parentIndex = INVALID_SKELETON_NODE_INDEX, .localTransform = glm::mat4(1.0f)},
        SkeletonNodeInfo{.name = "child", .parentIndex = 0, .localTransform = glm::mat4(1.0f)},
    };
    return skeleton;
}

SkeletonAnimationClip makeClip()
{
    SkeletonAnimationClip clip;
    clip.name           = "turn";
    clip.duration       = kDuration;
    clip.ticksPerSecond = 30.0;
    clip.channels.push_back(SkeletonAnimationChannel{
        .targetName  = "child",
        .nodeIndex   = 1,
        .rotationKeys = {
            SkeletonQuatKeyframe{.time = 0.0, .value = glm::quat(1.0f, 0.0f, 0.0f, 0.0f)},
            SkeletonQuatKeyframe{.time = kDuration,
                                 .value = glm::angleAxis(glm::radians(90.0f), glm::vec3(0.0f, 0.0f, 1.0f))},
        },
    });
    return clip;
}

// One step of `ticks` clip ticks with unit speed/tps, so the arithmetic in a
// case reads as the playhead value it produces.
double step(double time, EAnimatorPlayMode mode, bool playing, double fixedTime, double ticks)
{
    return AnimatorComponent::advancePlayhead(time, mode, playing, fixedTime, ticks, 1.0f, 1.0, kDuration);
}

} // namespace

// The wraparound case. Starting near the clip end and stepping over it must wrap,
// not clamp; a clamp-only playhead pins at 10 and every expectation below fails,
// so this case genuinely reads the Loop time policy.
TEST(SkeletonAnimatorPlaybackTest, LoopWrapsPastTheClipDuration)
{
    double t = 9.0;
    std::vector<double> seen;
    for (int i = 0; i < 4; ++i) {
        t = step(t, EAnimatorPlayMode::Loop, true, 0.0, 0.5);
        seen.push_back(t);
    }
    ASSERT_EQ(seen.size(), 4u);
    EXPECT_DOUBLE_EQ(seen[0], 9.5);
    EXPECT_DOUBLE_EQ(seen[1], 0.0); // 10 wraps to 0
    EXPECT_DOUBLE_EQ(seen[2], 0.5);
    EXPECT_DOUBLE_EQ(seen[3], 1.0);
}

// Once advances then clamps at the end and holds the last frame.
TEST(SkeletonAnimatorPlaybackTest, OnceClampsAndHoldsAtDuration)
{
    double t = 9.0;
    t = step(t, EAnimatorPlayMode::Once, true, 0.0, 0.5);
    EXPECT_DOUBLE_EQ(t, 9.5);
    t = step(t, EAnimatorPlayMode::Once, true, 0.0, 0.5);
    EXPECT_DOUBLE_EQ(t, 10.0);
    t = step(t, EAnimatorPlayMode::Once, true, 0.0, 5.0);
    EXPECT_DOUBLE_EQ(t, 10.0); // still held, never wraps
}

// FixedFrame holds its clip time no matter the delta (this is the deterministic
// capture pose): two very different steps land on the same frame.
TEST(SkeletonAnimatorPlaybackTest, FixedFrameHoldsItsTimeRegardlessOfDelta)
{
    EXPECT_DOUBLE_EQ(step(0.0, EAnimatorPlayMode::FixedFrame, true, 3.25, 0.1), 3.25);
    EXPECT_DOUBLE_EQ(step(9.9, EAnimatorPlayMode::FixedFrame, true, 3.25, 100.0), 3.25);
}

// A fixed time outside the clip clamps into [0, duration], reusing the same clamp.
TEST(SkeletonAnimatorPlaybackTest, FixedFrameClampsItsTimeToTheClip)
{
    EXPECT_DOUBLE_EQ(step(0.0, EAnimatorPlayMode::FixedFrame, true, 99.0, 0.1), kDuration);
    EXPECT_DOUBLE_EQ(step(0.0, EAnimatorPlayMode::FixedFrame, true, -3.0, 0.1), 0.0);
}

// Switching the playback mode mid-stream: the remaining playhead sequence obeys
// the new mode. Loop until near the end, then Once must clamp and hold.
TEST(SkeletonAnimatorPlaybackTest, SwitchToOnceHoldsTheRemainingSequence)
{
    double t = 8.5;
    t = step(t, EAnimatorPlayMode::Loop, true, 0.0, 0.5); // 9.0
    t = step(t, EAnimatorPlayMode::Loop, true, 0.0, 0.5); // 9.5
    ASSERT_DOUBLE_EQ(t, 9.5);

    t = step(t, EAnimatorPlayMode::Once, true, 0.0, 0.5); // clamps toward 10
    EXPECT_DOUBLE_EQ(t, 10.0);
    t = step(t, EAnimatorPlayMode::Once, true, 0.0, 2.0);
    EXPECT_DOUBLE_EQ(t, 10.0);
    (void)t;
}

// Same clip from the same start, stepped twice with the same delta sequence,
// samples byte-identical poses frame by frame -- the determinism a capture needs.
TEST(SkeletonAnimatorPlaybackTest, SameClipSameStartSamplesByteIdentical)
{
    const Skeleton              skeleton = makeSkeleton();
    const SkeletonAnimationClip clip     = makeClip();
    const double                deltas[] = {0.5, 0.75, 0.25, 1.0, 0.5};

    auto sampleSequence = [&]() {
        std::vector<SkeletonPose> poses;
        double                    t = 9.0;
        for (double delta : deltas) {
            t = step(t, EAnimatorPlayMode::Loop, true, 0.0, delta);
            SkeletonPose pose;
            SkeletonAnimationSampler::samplePose(skeleton, clip, t, true, pose);
            poses.push_back(std::move(pose));
        }
        return poses;
    };

    const std::vector<SkeletonPose> first  = sampleSequence();
    const std::vector<SkeletonPose> second = sampleSequence();
    ASSERT_EQ(first.size(), second.size());
    for (std::size_t frame = 0; frame < first.size(); ++frame) {
        ASSERT_EQ(first[frame].localTransforms.size(), second[frame].localTransforms.size());
        ASSERT_FALSE(first[frame].localTransforms.empty());
        EXPECT_EQ(std::memcmp(first[frame].localTransforms.data(),
                              second[frame].localTransforms.data(),
                              first[frame].localTransforms.size() * sizeof(glm::mat4)),
                  0)
            << "frame " << frame;
    }
}

// pinFixedFrame is the capture hook: it must move every animator to FixedFrame at
// one timeline moment, so the pose a screenshot sees is that moment -- not tick
// count * delta. This is the property that makes a capture reproducible without a
// fixed tick delta.
TEST(SkeletonAnimatorPlaybackTest, PinFixedFrameHoldsEveryAnimatorAtOneMoment)
{
    Scene scene("PinScene");
    auto* node = scene.createNode3D("Skinned", scene.getRootNode());
    ASSERT_NE(node, nullptr);
    Entity* entity = node->getEntity();
    ASSERT_NE(entity, nullptr);
    auto* animator = entity->addComponent<AnimatorComponent>();
    ASSERT_NE(animator, nullptr);
    animator->mode      = EAnimatorPlayMode::Loop;
    animator->_time     = 7.0;
    animator->fixedTime = 0.0;

    SkeletonAnimationSystem::pinFixedFrame(scene, 3.25);

    auto* pinned = entity->getComponent<AnimatorComponent>();
    ASSERT_NE(pinned, nullptr);
    EXPECT_EQ(pinned->mode, EAnimatorPlayMode::FixedFrame);
    // No clip resolved here, so seconds pass through as ticks at 1 tick/s.
    EXPECT_DOUBLE_EQ(pinned->fixedTime, 3.25);
    EXPECT_TRUE(pinned->isPoseDirty());
}

// Two different pinned moments must be different frames: the reversed evidence
// that "byte-identical twice" is not just two frames that both skipped animation.
TEST(SkeletonAnimatorPlaybackTest, DifferentPinnedMomentsAreDifferentFrames)
{
    const Skeleton              skeleton = makeSkeleton();
    const SkeletonAnimationClip clip     = makeClip();

    auto sampleAt = [&](double fixedTick) {
        const double t = AnimatorComponent::advancePlayhead(0.0, EAnimatorPlayMode::FixedFrame, true,
                                                            fixedTick, 0.5, 1.0f, 1.0, kDuration);
        SkeletonPose pose;
        SkeletonAnimationSampler::samplePose(skeleton, clip, t, false, pose);
        return pose;
    };

    const SkeletonPose early = sampleAt(1.0);
    const SkeletonPose late  = sampleAt(8.0);
    ASSERT_EQ(early.localTransforms.size(), late.localTransforms.size());
    ASSERT_FALSE(early.localTransforms.empty());
    EXPECT_NE(std::memcmp(early.localTransforms.data(), late.localTransforms.data(),
                          early.localTransforms.size() * sizeof(glm::mat4)),
              0)
        << "two pinned moments produced the same pose; the capture would not be evidence";
}

// A scene can author the held frame as a playback mode; the automation pin only
// writes the same component fields. Both routes must land on one playhead.
TEST(SkeletonAnimatorPlaybackTest, AuthoredFixedFrameAndTheAutomationPinAgree)
{
    reflection::DeferredInitializerQueue::instance().executeAll();

    Scene scene("AuthoredFixedFrame");
    auto* node = scene.createNode3D("Skinned", scene.getRootNode());
    ASSERT_NE(node, nullptr);
    Entity* entity = node->getEntity();
    ASSERT_NE(entity, nullptr);
    auto* animator = entity->addComponent<AnimatorComponent>();
    ASSERT_NE(animator, nullptr);

    const auto typeIndex = ECSRegistry::get().getTypeIndex(FName("AnimatorComponent"));
    ASSERT_TRUE(typeIndex.has_value());
    nlohmann::json authored = {{"mode", "FixedFrame"}, {"fixedTime", 3.25}};
    readComponentJson(animator, *typeIndex, authored, "AnimatorComponent");

    EXPECT_EQ(animator->mode, EAnimatorPlayMode::FixedFrame);
    EXPECT_DOUBLE_EQ(animator->fixedTime, 3.25);
    const double authoredTime = AnimatorComponent::advancePlayhead(
        0.0, animator->mode, animator->playing, animator->fixedTime, 0.5, 1.0f, 30.0, kDuration);

    SkeletonAnimationSystem::pinFixedFrame(scene, 3.25);
    auto* pinned = entity->getComponent<AnimatorComponent>();
    ASSERT_NE(pinned, nullptr);
    const double pinnedTime = AnimatorComponent::advancePlayhead(
        pinned->_time, pinned->mode, pinned->playing, pinned->fixedTime, 0.5, 1.0f, 30.0, kDuration);
    EXPECT_DOUBLE_EQ(pinnedTime, authoredTime);
}

// The pin names a timeline moment in seconds and each clip converts it through
// its own tick rate, so one moment lands on the same pose in clips with
// different tick rates.
TEST(SkeletonAnimatorPlaybackTest, PinConvertsThroughTheClipTickRate)
{
    Scene scene("PinTickRate");
    auto* node = scene.createNode3D("Skinned", scene.getRootNode());
    ASSERT_NE(node, nullptr);
    Entity* entity = node->getEntity();
    ASSERT_NE(entity, nullptr);
    auto* animator = entity->addComponent<AnimatorComponent>();
    ASSERT_NE(animator, nullptr);
    animator->_skeleton = std::make_shared<Skeleton>(makeSkeleton());
    animator->_clip     = std::make_shared<const SkeletonAnimationClip>(makeClip()); // 30 ticks/s

    SkeletonAnimationSystem::pinFixedFrame(scene, 0.2);

    EXPECT_EQ(animator->mode, EAnimatorPlayMode::FixedFrame);
    EXPECT_DOUBLE_EQ(animator->fixedTime, 6.0); // 0.2 s * 30 ticks/s, inside the 10 s clip
}

} // namespace ya
