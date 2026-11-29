// Surface identity and registry cases: they need a real window and a real
// device, but never present anything, so they run in the unattended gate.
//
// The cases that do present live in Source/WindowedPresent/, because a present
// on a window the compositor is not servicing blocks until someone is watching
// the screen. What stays here is what is local: registering a window, releasing
// its surface id, and the pure frame bookkeeping that needs no device.

#include "WindowedSurfaceSupport.h"

#include <gtest/gtest.h>

namespace ya
{

using test::createTestWindow;
using test::testRenderCI;
using test::testSurfaceDesc;

/// A surface id names a registry slot AND which tenant of that slot it is.
///
/// Releasing a surface and registering another window of the same size is the
/// case that tells the two apart: the second registration takes the slot back,
/// and the id held for the first must resolve to nothing rather than quietly
/// naming the new window. That is what an app holding "the surface I present"
/// across a tear-off window closing and reopening depends on.
TEST(RHISurfaceContext, AReleasedSurfaceIdDoesNotResolveToTheNextTenantOfItsSlot)
{
    if (!test::vulkanDeviceAvailable()) {
        GTEST_SKIP() << "the Vulkan backend is not compiled into this build";
    }
    SDLNativeWindow startupWindow;
    SDLNativeWindow firstWindow;
    SDLNativeWindow secondWindow;
    if (!createTestWindow(startupWindow, "MW-211-A", 160, 120) ||
        !createTestWindow(firstWindow, "MW-211-B", 200, 150) ||
        !createTestWindow(secondWindow, "MW-211-C", 200, 150)) {
        GTEST_SKIP() << "SDL native window create failed";
    }

    const RenderCreateInfo renderCI = testRenderCI(startupWindow, 160, 120);
    IRender*               render   = IRender::create(renderCI);
    ASSERT_NE(render, nullptr);
    ASSERT_TRUE(render->init(renderCI));

    const SurfaceId firstId = render->createSurfaceContext(firstWindow, testSurfaceDesc(200, 150));
    ASSERT_TRUE(firstId.valid());
    EXPECT_EQ(render->findSurface(firstId)->getNativeWindow(), &firstWindow);

    ASSERT_TRUE(render->destroySurfaceContext(firstId));
    // Released: the id names nothing, and so does the released window.
    EXPECT_EQ(render->findSurface(firstId), nullptr);
    EXPECT_EQ(render->findSurface(firstWindow), nullptr);
    EXPECT_FALSE(render->findSurfaceId(firstWindow).valid());
    // A released id cannot act on the registry either.
    EXPECT_FALSE(render->destroySurfaceContext(firstId));

    const SurfaceId secondId = render->createSurfaceContext(secondWindow, testSurfaceDesc(200, 150));
    ASSERT_TRUE(secondId.valid());
    EXPECT_EQ(secondId.index, firstId.index) << "the freed slot should be reused";
    EXPECT_NE(secondId.generation, firstId.generation) << "a reused slot is a new tenant";
    EXPECT_EQ(render->findSurface(firstId), nullptr) << "the stale id must not name the new window";
    EXPECT_EQ(render->findSurface(secondId)->getNativeWindow(), &secondWindow);

    render->waitIdle();
    render->destroy();
    delete render;
}

TEST(PresentFrameTest, AcquiredRequiresSurfaceAndNonNegativeImage)
{
    FPresentFrame frame;
    EXPECT_FALSE(frame.acquired());
    frame.imageIndex = 0;
    EXPECT_FALSE(frame.acquired());
    frame.imageIndex = -1;
    EXPECT_FALSE(frame.acquired());
}

} // namespace ya
