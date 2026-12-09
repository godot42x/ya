// Two questions share one authority: "which backend does this build carry" and
// "give me a device for it". A staged backend switch is only meaningful if both
// answer the same thing, so the cases below pin that agreement and the
// frame-boundary staging that rides on it.

#include "Render3D/RenderRuntime.h"

#include "RHI/Core/CommandBuffer.h"
#include "RHI/Core/RenderResourceFactory.h"
#include "RHI/Render.h"

#include "TestNullCommandSink.h"

#include <gtest/gtest.h>

#include <memory>

namespace ya
{
namespace
{

/// The pool stores the pointer and never records through it here, but it still has to be a real
/// buffer: a fabricated address would only pass because nothing touched it, and the next change
/// to what acquire() does with the buffer would crash a green test.
CommandBuffer* recordingCommandBuffer(TestNullCommandSink& sink)
{
    static CommandBuffer buffer(sink);
    return &buffer;
}

/// Only what FrameRecordingPool::init() needs: it stores the factory and builds
/// an upload arena, and an acquire allocates nothing. Returning null from every
/// create is honest for a test that never draws.
class NullResourceFactory final : public IRenderResourceFactory
{
  public:
    std::shared_ptr<IBuffer>    createBuffer(const BufferCreateInfo&) override { return nullptr; }
    std::shared_ptr<Sampler>    createSampler(const SamplerDesc&) override { return nullptr; }
    std::shared_ptr<IImage>     createImage(const ImageCreateInfo&) override { return nullptr; }
    std::shared_ptr<IImage>     importImage(const ImportedImageDesc&) override { return nullptr; }
    std::shared_ptr<IImageView> createImageView(std::shared_ptr<IImage>, const ImageViewCreateInfo&) override
    {
        return nullptr;
    }
};

TEST(RenderAPISwitchTest, BackendNamesArePrintable)
{
    EXPECT_STREQ(ERenderAPI::getName(ERenderAPI::None), "None");
    EXPECT_STREQ(ERenderAPI::getName(ERenderAPI::Vulkan), "Vulkan");
    EXPECT_STREQ(ERenderAPI::getName(ERenderAPI::OpenGL), "OpenGL");
    EXPECT_STREQ(ERenderAPI::getName(ERenderAPI::Metal), "Metal");
    // An out-of-range value still has to print: that is what a corrupt request
    // looks like in a log.
    EXPECT_STREQ(ERenderAPI::getName(ERenderAPI::ENUM_MAX), "Invalid");
}

/// Vulkan's availability is macro-derived: the macro is what puts the device
/// class in the build. GL has no macro answer -- its target is compiled but its
/// device is a later step -- so its expectation is the tripwire in
/// AvailabilityAgreesWithConstruction, not a second copy here.
TEST(RenderAPISwitchTest, AvailabilityMatchesWhatThisBuildCompiles)
{
#if YA_HAVE_VULKAN_BACKEND
    EXPECT_TRUE(IRender::isRenderAPIAvailable(ERenderAPI::Vulkan));
#else
    EXPECT_FALSE(IRender::isRenderAPIAvailable(ERenderAPI::Vulkan));
#endif
}

TEST(RenderAPISwitchTest, NonDeviceAPIsAreNeverAvailable)
{
    for (ERenderAPI::T api : {ERenderAPI::None, ERenderAPI::DirectX12, ERenderAPI::Metal, ERenderAPI::ENUM_MAX}) {
        EXPECT_FALSE(IRender::isRenderAPIAvailable(api)) << ERenderAPI::getName(api);
    }
}

/// The gate and the factory are one answer: whatever is reported available must
/// hand back a device, and whatever is not must refuse (instead of asking for a
/// device and getting a null later).
TEST(RenderAPISwitchTest, AvailabilityAgreesWithConstruction)
{
    for (ERenderAPI::T api : {ERenderAPI::Vulkan,
                              ERenderAPI::OpenGL,
                              ERenderAPI::None,
                              ERenderAPI::DirectX12,
                              ERenderAPI::Metal,
                              ERenderAPI::ENUM_MAX}) {
        RenderCreateInfo ci{};
        ci.renderAPI = api;
        // No destroy(): these devices were never init()'d, and a backend's
        // destructor is deliberately side-effect free.
        std::unique_ptr<IRender> device(IRender::create(ci));
        EXPECT_EQ(device != nullptr, IRender::isRenderAPIAvailable(api))
            << ERenderAPI::getName(api) << " answered differently to 'available' and 'create'";
    }

#if YA_HAVE_GL_BACKEND
    // The GL device landed (S4), so "compiled in" now means "available": the
    // gate, the factory's case and this expectation flipped together, which is
    // the tripwire this test was holding. The loop above already proves the two
    // answers agree with create().
    EXPECT_TRUE(IRender::isRenderAPIAvailable(ERenderAPI::OpenGL));
#else
    EXPECT_FALSE(IRender::isRenderAPIAvailable(ERenderAPI::OpenGL));
#endif
}

TEST(RenderAPISwitchTest, FreshRuntimeNamesNoBackendAndStagesNothing)
{
    RenderRuntime runtime;

    EXPECT_EQ(runtime.getRenderAPI(), ERenderAPI::None);
    EXPECT_EQ(runtime.getPendingRenderAPI(), ERenderAPI::None);
    EXPECT_EQ(runtime.getWindowRenderAPI(), ERenderAPI::None);
    EXPECT_FALSE(runtime.hasPendingAPIChange());
    EXPECT_FALSE(runtime.hasOpenFrameRecording());
}

/// A request is staged, never applied: the running device and the window
/// pairing stay as they were until the frame boundary.
TEST(RenderAPISwitchTest, RequestForAWindowThatCannotPresentItIsRefused)
{
    RenderRuntime runtime;
    runtime.currentRenderAPI = ERenderAPI::Vulkan;
    runtime.setWindowRenderAPI(ERenderAPI::Vulkan);

    // The window's platform flags were fixed when the host built it, so a
    // device for another backend would have nothing to present through.
    runtime.requestAPIChange(ERenderAPI::OpenGL);

    EXPECT_EQ(runtime.getRenderAPI(), ERenderAPI::Vulkan);
    EXPECT_FALSE(runtime.hasPendingAPIChange());
}

TEST(RenderAPISwitchTest, AvailableBackendOnAPairedWindowIsStaged)
{
    if (!IRender::isRenderAPIAvailable(ERenderAPI::OpenGL)) {
        GTEST_SKIP() << "this build compiles no OpenGL backend";
    }

    RenderRuntime runtime;
    runtime.currentRenderAPI = ERenderAPI::Vulkan;
    // The host rebuilt its window for GL and said so (see setWindowRenderAPI).
    runtime.setWindowRenderAPI(ERenderAPI::OpenGL);

    runtime.requestAPIChange(ERenderAPI::OpenGL);

    EXPECT_EQ(runtime.getRenderAPI(), ERenderAPI::Vulkan) << "a request must not change the running backend";
    ASSERT_TRUE(runtime.hasPendingAPIChange());
    EXPECT_EQ(runtime.getPendingRenderAPI(), ERenderAPI::OpenGL);
}

/// A request that names no device backend is refused, and it does not cancel a
/// request that was already staged.
TEST(RenderAPISwitchTest, NonBackendRequestNeitherStagesNorCancels)
{
    RenderRuntime runtime;
    runtime.currentRenderAPI = ERenderAPI::Vulkan;
    runtime.setWindowRenderAPI(ERenderAPI::Vulkan);
    runtime._pendingRenderAPI = ERenderAPI::OpenGL;

    runtime.requestAPIChange(ERenderAPI::DirectX12);

    EXPECT_EQ(runtime.getPendingRenderAPI(), ERenderAPI::OpenGL) << "an invalid request must not disturb the staged one";
}

/// Naming the running backend is the cancel path.
TEST(RenderAPISwitchTest, NamingTheRunningBackendCancelsAStagedSwitch)
{
    RenderRuntime runtime;
    runtime.currentRenderAPI = ERenderAPI::Vulkan;
    runtime.setWindowRenderAPI(ERenderAPI::Vulkan);
    runtime._pendingRenderAPI = ERenderAPI::OpenGL;

    runtime.requestAPIChange(ERenderAPI::Vulkan);

    EXPECT_FALSE(runtime.hasPendingAPIChange());
}

/// The frame boundary is the whole point: a switch requested while a recording
/// is open stays staged instead of tearing the device out from under it.
TEST(RenderAPISwitchTest, OpenRecordingRefusesTheSwitch)
{
    // Declared before the pool that borrows it: the pool outlives the factory
    // only if the factory is destroyed last.
    NullResourceFactory factory;
    TestNullCommandSink sink;
    RenderRuntime       runtime;
    runtime.currentRenderAPI = ERenderAPI::Vulkan;
    runtime.setWindowRenderAPI(ERenderAPI::Vulkan);

    ASSERT_TRUE(runtime._submissions.init(factory));
    ASSERT_NE(runtime._submissions.acquire(0, /*frameToken=*/1, recordingCommandBuffer(sink)), nullptr);
    ASSERT_TRUE(runtime.hasOpenFrameRecording());

    // A request that bypassed requestAPIChange (the apply step is a safety net
    // for exactly that) must still respect the boundary.
    runtime._pendingRenderAPI = ERenderAPI::OpenGL;

    EXPECT_FALSE(runtime.applyPendingAPISwitchNow());
    EXPECT_EQ(runtime.getRenderAPI(), ERenderAPI::Vulkan);
    EXPECT_EQ(runtime.getPendingRenderAPI(), ERenderAPI::OpenGL) << "a refused switch stays staged, it is not dropped";

    // Sealing the recording reaches the boundary, but a backend this build/window
    // cannot use is still refused -- and the running backend survives it.
    ASSERT_TRUE(runtime._submissions.get(0)->finish());
    EXPECT_FALSE(runtime.hasOpenFrameRecording());
    EXPECT_FALSE(runtime.applyPendingAPISwitchNow());
    EXPECT_EQ(runtime.getRenderAPI(), ERenderAPI::Vulkan);
    EXPECT_FALSE(runtime.hasPendingAPIChange());
}

/// A target that is not usable here must never cost the caller the working
/// device: the apply step drops the request and keeps it.
TEST(RenderAPISwitchTest, UnusableTargetKeepsTheRunningBackend)
{
    RenderRuntime runtime;
    runtime.currentRenderAPI = ERenderAPI::Vulkan;
    runtime.setWindowRenderAPI(ERenderAPI::Vulkan);
    runtime._pendingRenderAPI = ERenderAPI::OpenGL;

    // No open recording, so the refusal comes from the gates, not the boundary.
    EXPECT_FALSE(runtime.applyPendingAPISwitchNow());
    EXPECT_EQ(runtime.getRenderAPI(), ERenderAPI::Vulkan);
    EXPECT_FALSE(runtime.hasPendingAPIChange());
}

} // namespace
} // namespace ya
