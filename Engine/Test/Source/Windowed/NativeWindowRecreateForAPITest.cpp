#include "RHI/NativeWindow.h"
#include "RHI/Render.h"

#include <SDL3/SDL.h>
#include <gtest/gtest.h>

namespace ya
{

namespace
{

WindowCreateInfo windowDesc(ERenderAPI::T api, const char* title)
{
    return WindowCreateInfo{
        .renderAPI = api,
        .title     = title,
        .width     = 160,
        .height    = 120,
    };
}

Uint32 surfaceFlags(const SDLNativeWindow& window)
{
    const Uint32 flags = SDL_GetWindowFlags(static_cast<SDL_Window*>(window.getNativeWindowHandle()));
    return flags & (SDL_WINDOW_OPENGL | SDL_WINDOW_VULKAN);
}

} // namespace

/// A window's surface type is fixed when SDL creates it, so hosting another API
/// means a NEW window. The observable consequence is the surface flag: this case
/// fails on a recreateForAPI that answers true without rebuilding, because the
/// flags would still name the API the window was first created for.
TEST(NativeWindow, RecreateForAPIRebuildsTheWindowSurfaceType)
{
    SDLNativeWindow window;
    ASSERT_TRUE(window.init());
    ASSERT_TRUE(window.recreate(windowDesc(ERenderAPI::Vulkan, "RecreateForAPI")));
    ASSERT_EQ(surfaceFlags(window), Uint32(SDL_WINDOW_VULKAN));

    ASSERT_TRUE(window.recreateForAPI(ERenderAPI::OpenGL));
    EXPECT_EQ(surfaceFlags(window), Uint32(SDL_WINDOW_OPENGL))
        << "a window rebuilt for OpenGL must be an OpenGL window";

    ASSERT_TRUE(window.recreateForAPI(ERenderAPI::Vulkan));
    EXPECT_EQ(surfaceFlags(window), Uint32(SDL_WINDOW_VULKAN))
        << "and rebuilding back must drop the OpenGL surface type";
}

/// Rebuilding for the API the window already hosts is a no-op that reports
/// success: a device started on a window already built for it must not destroy
/// and recreate it, because that would invalidate the caller's window handle
/// (and, for Vulkan, the surface created from it).
TEST(NativeWindow, RecreateForAPISameApiKeepsTheWindow)
{
    SDLNativeWindow window;
    ASSERT_TRUE(window.init());
    ASSERT_TRUE(window.recreate(windowDesc(ERenderAPI::Vulkan, "RecreateForAPI")));

    void* before = window.getNativeWindowHandle();
    ASSERT_NE(before, nullptr);
    EXPECT_TRUE(window.recreateForAPI(ERenderAPI::Vulkan));
    EXPECT_EQ(window.getNativeWindowHandle(), before);
}

/// Without a window there is nothing to rebuild, and answering true would let a
/// device believe it has a presentable surface.
TEST(NativeWindow, RecreateForAPIWithoutAWindowFails)
{
    SDLNativeWindow window;
    EXPECT_FALSE(window.recreateForAPI(ERenderAPI::OpenGL));
}

} // namespace ya
