// A device is created for presentation surfaces, not for windows with window
// policy. This case is a compile-time pin: a surface that implements only the
// narrow contract must be usable as a startup surface, which fails to compile
// the moment the field widens back to INativeWindow*.

#include "RHI/Core/INativePresentationSurface.h"
#include "RHI/RenderDefines.h"

#include <gtest/gtest.h>

#include <type_traits>

namespace ya
{
namespace
{

struct PopupSurface final : INativePresentationSurface
{
    [[nodiscard]] bool isPresentable() const override { return true; }
    void               getWindowSize(int& width, int& height) override
    {
        width  = 160;
        height = 120;
    }
    void getDrawableSize(int& width, int& height) override
    {
        width  = 320;
        height = 240;
    }
    [[nodiscard]] float getDpiScale() const override { return 2.0f; }
};

static_assert(std::is_same_v<decltype(StartupSurfaceDesc::surface), INativePresentationSurface*>,
              "a startup surface must accept any presentation surface, not only a window");

TEST(StartupSurfaceNarrowingTest, APopupSurfaceCanBeAStartupSurface)
{
    PopupSurface      popup;
    RenderCreateInfo ci{
        .renderAPI       = ERenderAPI::Vulkan,
        .startupSurfaces = {StartupSurfaceDesc{.surface = &popup}},
    };

    ASSERT_EQ(ci.startupSurfaces.size(), 1u);
    ASSERT_EQ(ci.startupSurfaces.front().surface, &popup);

    int width  = 0;
    int height = 0;
    ci.startupSurfaces.front().surface->getDrawableSize(width, height);
    EXPECT_EQ(width, 320);
    EXPECT_EQ(height, 240);
}

} // namespace
} // namespace ya
