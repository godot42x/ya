// Skinned animation reaches the GPU as one palette array per scene revision.
// The mesh itself needs a full render pipeline, which a test cannot build, so
// this case pins the data half: the animation systems' sampling produces the
// palette the extractor hands the device, SceneSkinningCache uploads it, and
// the bytes read back from device memory are those matrices -- different across
// the clip, byte-identical when the clip has not moved, and one copy per flight.

#include "Render3D/Common/SceneSkinningCache.h"
#include "Render3D/SceneRenderData.h"
#include "RHI/Core/Buffer.h"
#include "RHI/Core/RenderResourceFactory.h"
#include "RHI/Render.h"
#include "Resource/Core/Skeleton.h"
#include "Resource/Core/SkeletonAnimationSampler.h"
#include "Scene/Core/Scene.h"
#include "WindowedSurfaceSupport.h"

#include <gtest/gtest.h>

#include <glm/glm.hpp>

#include <cstring>
#include <vector>

namespace ya
{
namespace
{

using test::createTestWindow;
using test::testRenderCI;

constexpr double kWaveDuration = 2.0;

/// Two nodes, one bone: the child slides along X, so a pose sampled mid-clip
/// has a visibly different translation than the pose at zero.
Skeleton makeWaveSkeleton()
{
    Skeleton skeleton;
    skeleton.name  = "Wave";
    skeleton.nodes = {
        SkeletonNodeInfo{.name = "root", .parentIndex = INVALID_SKELETON_NODE_INDEX},
        SkeletonNodeInfo{.name        = "child",
                         .parentIndex = 0,
                         .localTransform =
                             glm::translate(glm::mat4(1.0f), glm::vec3(1.0f, 0.0f, 0.0f))},
    };
    skeleton.bones = {
        SkeletonBoneInfo{.name = "child", .id = 0, .nodeIndex = 1, .offsetMatrix = glm::mat4(1.0f)},
    };
    skeleton.rootNodeIndex = 0;
    skeleton.rootBoneIndex = 0;
    return skeleton;
}

SkeletonAnimationClip makeWaveClip()
{
    SkeletonAnimationClip clip;
    clip.name     = "Wave";
    clip.duration = kWaveDuration;
    clip.channels.push_back(SkeletonAnimationChannel{
        .targetName = "child",
        .nodeIndex  = 1,
        .boneIndex  = 0,
        .positionKeys =
            {
                SkeletonVectorKeyframe{.time = 0.0, .value = glm::vec3(1.0f, 0.0f, 0.0f)},
                SkeletonVectorKeyframe{.time = kWaveDuration, .value = glm::vec3(3.0f, 0.0f, 0.0f)},
            },
    });
    return clip;
}

/// The extractor's conversion (RenderFrameExtractor::registerSkinningPalette):
/// the pose's bone matrices are the palette, the rest stays at identity.
RenderSkinningPalette paletteFromPose(const SkeletonPose& pose)
{
    RenderSkinningPalette palette;
    for (size_t bone = 0; bone < pose.boneMatrices.size() && bone < palette.boneMatrices.size(); ++bone) {
        palette.boneMatrices[bone] = pose.boneMatrices[bone];
    }
    return palette;
}

glm::mat4 paletteBone(const RenderSkinningPalette& palette, size_t bone)
{
    return palette.boneMatrices[bone];
}

/// Host-visible readback, the same verb the renderer uses when it maps a
/// CpuToGpu buffer.
std::vector<glm::mat4> readPoseMatrices(IBuffer& buffer, size_t matrices)
{
    std::vector<glm::mat4> readback(matrices);
    auto*                  mapped = buffer.map<glm::mat4>();
    if (mapped != nullptr) {
        std::memcpy(readback.data(), mapped, matrices * sizeof(glm::mat4));
        buffer.unmap();
    }
    return readback;
}

std::vector<glm::mat4> toMatrices(const RenderSkinningPalette& palette, size_t bones)
{
    return std::vector<glm::mat4>(palette.boneMatrices.begin(),
                                  palette.boneMatrices.begin() + static_cast<std::ptrdiff_t>(bones));
}

TEST(SkinningPaletteUploadTest, TheDeviceHoldsTheAnimatedPaletteAndOnlyChangesWhenTheClipDoes)
{
    if (!test::vulkanDeviceAvailable()) {
        GTEST_SKIP() << "the Vulkan backend is not compiled into this build";
    }

    SDLNativeWindow window;
    ASSERT_TRUE(createTestWindow(window, "SkinningPaletteUploadTest", 160, 120));

    const RenderCreateInfo renderCI = testRenderCI(window, 160, 120);
    IRender*               render   = IRender::create(renderCI);
    ASSERT_NE(render, nullptr);
    ASSERT_TRUE(render->init(renderCI));

    IRenderResourceFactory* factory = render->getResourceFactory();
    ASSERT_NE(factory, nullptr);

    const Skeleton            skeleton    = makeWaveSkeleton();
    const SkeletonAnimationClip clip      = makeWaveClip();
    const SkeletonPose        startPose   = SkeletonAnimationSampler::samplePose(skeleton, clip, 0.0, false);
    const SkeletonPose        middlePose  = SkeletonAnimationSampler::samplePose(skeleton, clip, kWaveDuration * 0.5, false);
    ASSERT_EQ(skeleton.bones.size(), 1u);
    ASSERT_EQ(startPose.boneMatrices.size(), 1u);
    ASSERT_EQ(middlePose.boneMatrices.size(), 1u);

    // The palettes differ before anything touches the GPU: the child slid 1.0 to 2.0.
    const RenderSkinningPalette startPalette  = paletteFromPose(startPose);
    const RenderSkinningPalette middlePalette = paletteFromPose(middlePose);
    EXPECT_FLOAT_EQ(paletteBone(startPalette, 0)[3].x, 1.0f);
    EXPECT_FLOAT_EQ(paletteBone(middlePalette, 0)[3].x, 2.0f);

    {
        // Declared after the device so the cache's buffers die before it does.
        SceneSkinningCache cache;
        Scene               scene{"SkinningPaletteUploadTest"};

        const auto startBuffer = cache.resolve(&scene, 1, &startPalette, 1, 0, *factory, "Test");
        ASSERT_NE(startBuffer, nullptr);
        // Read before the next upload: the cache writes into the same buffer object.
        const auto startReadback = readPoseMatrices(*startBuffer, 1);
        EXPECT_EQ(startReadback, toMatrices(startPalette, 1))
            << "the device must hold the sampled palette";

        // A later frame of the same revision re-uploads: same palette slot, new values.
        const auto middleBuffer  = cache.resolve(&scene, 1, &middlePalette, 1, 0, *factory, "Test");
        ASSERT_NE(middleBuffer, nullptr);
        EXPECT_EQ(middleBuffer.get(), startBuffer.get()) << "content changes must not recreate the buffer";
        const auto middleReadback = readPoseMatrices(*middleBuffer, 1);
        EXPECT_EQ(middleReadback, toMatrices(middlePalette, 1)) << "the device must follow the clip";
        EXPECT_NE(middleReadback, startReadback)
            << "two moments of the clip must not read back as the same skin";

        // The matrices the device holds are the skin: a vertex at the origin sits on the
        // bone, so it travels with the clip (1.0 -> 2.0 along X).
        EXPECT_FLOAT_EQ((startReadback[0] * glm::vec4(0.0f, 0.0f, 0.0f, 1.0f)).x, 1.0f);
        EXPECT_FLOAT_EQ((middleReadback[0] * glm::vec4(0.0f, 0.0f, 0.0f, 1.0f)).x, 2.0f);

        // Content unchanged: the cache hands back the same buffer and leaves the bytes alone.
        const auto repeatBuffer = cache.resolve(&scene, 1, &middlePalette, 1, 0, *factory, "Test");
        EXPECT_EQ(repeatBuffer.get(), middleBuffer.get());
        EXPECT_EQ(readPoseMatrices(*repeatBuffer, 1), middleReadback);

        // Each flight owns a copy, so the next frame's upload cannot overwrite what is in flight.
        const auto otherFlight = cache.resolve(&scene, 1, &startPalette, 1, 1, *factory, "Test");
        ASSERT_NE(otherFlight, nullptr);
        EXPECT_NE(otherFlight.get(), middleBuffer.get());
        EXPECT_EQ(readPoseMatrices(*otherFlight, 1), toMatrices(startPalette, 1));
        EXPECT_EQ(readPoseMatrices(*middleBuffer, 1), middleReadback)
            << "drawing from one flight must not disturb the other flight's palette";
    }

    render->waitIdle();
    render->destroy();
    delete render;
}

} // namespace
} // namespace ya
