#include "ECS/Systems/AnimatorComponent.h"
#include "Resource/Core/SkeletonAnimationSampler.h"

#include <gtest/gtest.h>
#include <glm/gtc/quaternion.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <cstring>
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

} // namespace ya
