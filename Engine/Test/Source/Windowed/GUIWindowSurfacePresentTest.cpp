#include "GUI/Host/GUIWindowManager.h"
#include "GUI/Host/GUIWindowPresent.h"
#include "RHI/Core/PresentFrame.h"
#include "RHI/Core/RenderSurfaceContext.h"
#include "RHI/Core/Swapchain.h"
#include "RHI/NativeWindow.h"
#include "RHI/Render.h"

#include <SDL3/SDL.h>

#include <gtest/gtest.h>
#include <memory>
#include <vector>

namespace ya
{
namespace
{

struct EmptyDelegate final : IGUIAppDelegate
{
    void buildUI(WidgetTree&) override {}
};

bool createTestWindow(SDLNativeWindow& window, const char* title, uint32_t width, uint32_t height)
{
    if (!window.init()) {
        return false;
    }
    return window.recreate(WindowCreateInfo{
        .renderAPI = ERenderAPI::Vulkan,
        .title     = title,
        .width     = width,
        .height    = height,
    });
}

RenderCreateInfo testRenderCI(INativeWindow& startupWindow, uint32_t width, uint32_t height)
{
    return RenderCreateInfo{
        .renderAPI = ERenderAPI::Vulkan,
        .startupSurfaces = {
            StartupSurfaceDesc{
                .window      = &startupWindow,
                .swapchainCI = SwapchainCreateInfo{.width = width, .height = height},
            },
        },
    };
}

/// The windows a manager presents through are declared before the frame acquires
/// anything, so that the application -- not the window -- owns acquire, submit
/// and present (see FPresentableSurface and plan AB4-2d).
///
/// What this pins is the declaration half: the set is exactly the windows this
/// manager holds device surfaces for, each named by the id the device knows, and
/// it is live rather than cached. The recording half is covered where a device
/// with draw pipelines exists; a manager-level test has no PSOs to record with.
TEST(GUIWindowSurfacePresentTest, TheManagerDeclaresTheWindowsTheApplicationAcquiresFor)
{
    // One window here on purpose: the startup surface belongs to the device, and
    // the windows this manager presents through are the ones IT opens (it owns
    // their native windows), which is exactly the set the application collects.
    SDLNativeWindow startupWindow;
    if (!createTestWindow(startupWindow, "AB4-2d-Declare-A", 160, 120)) {
        GTEST_SKIP() << "SDL native window create failed";
    }

    const RenderCreateInfo renderCI = testRenderCI(startupWindow, 160, 120);
    IRender*               render   = IRender::create(renderCI);
    ASSERT_NE(render, nullptr);
    ASSERT_TRUE(render->init(renderCI));

    GUIWindowManager manager;
    ASSERT_TRUE(manager.init());
    EmptyDelegate delegate;

    std::vector<FPresentableSurface> declared;
    manager.collectPresentableSurfaces(declared);
    EXPECT_TRUE(declared.empty()) << "a manager with no windows presents through nothing";

    const FGUIWindowHostConfig config{
        .title  = "AB4-2d-Declare-B",
        .width  = 200,
        .height = 150,
    };
    const GUIWindowId extraId = manager.createSession(config, delegate, render);
    if (extraId == 0) {
        GTEST_SKIP() << "the device refused a surface for the extra window";
    }

    declared.clear();
    manager.collectPresentableSurfaces(declared);
    ASSERT_EQ(declared.size(), 1u);
    EXPECT_TRUE(declared[0].id.valid());
    ASSERT_NE(declared[0].surface, nullptr);
    // The id names the same surface the device does: state filed by pointer alone
    // would belong to a reopened window that landed on the same address.
    EXPECT_EQ(declared[0].surface, render->findSurface(declared[0].id));
    // And it is this manager's window, not the device's startup surface: the set
    // carries no first-window privilege, because a window stops being "the
    // startup one" the moment it is not the one that happens to be first.
    EXPECT_NE(declared[0].surface, render->findSurface(startupWindow));

    // Both preparation steps are safe with nothing pending, and they do not
    // invent or drop windows.
    manager.preparePresentableSurfaces();
    declared.clear();
    manager.collectPresentableSurfaces(declared);
    EXPECT_EQ(declared.size(), 1u);

    // A surface this manager does not hold records nothing: the token the
    // application would hand in is meaningless for it.
    EXPECT_EQ(manager.recordSurfaceContent(SurfaceId{.index = 99, .generation = 3}, 0), nullptr);

    ASSERT_TRUE(manager.destroySession(extraId));
    declared.clear();
    manager.collectPresentableSurfaces(declared);
    EXPECT_TRUE(declared.empty()) << "the set is live: a closed window is not presented through";

    render->waitIdle();
    render->destroy();
    delete render;
}

} // namespace
} // namespace ya
