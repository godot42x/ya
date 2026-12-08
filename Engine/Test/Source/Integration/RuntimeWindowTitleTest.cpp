// The title is the only place a reader of a running window learns which backend and device came
// up. It used to name the device only, so a GL run and a Vulkan run on the same machine read the
// same.

#include "GameRuntime/Lifecycle/WindowTitle.h"

#include <gtest/gtest.h>

namespace ya
{

TEST(RuntimeWindowTitleTest, NamesTheBackendThatCameUp)
{
    EXPECT_EQ(runtimeWindowTitle("YA", ERenderAPI::OpenGL, ""), "YA(OpenGL)");
    EXPECT_EQ(runtimeWindowTitle("YA", ERenderAPI::Vulkan, ""), "YA(Vulkan)");
}

TEST(RuntimeWindowTitleTest, NamesTheDeviceAfterTheBackend)
{
    EXPECT_EQ(runtimeWindowTitle("YA", ERenderAPI::OpenGL, "Apple M5"), "YA(OpenGL, Apple M5)");
}

TEST(RuntimeWindowTitleTest, TheTwoBackendsDoNotShareALabel)
{
    const std::string gl  = runtimeWindowTitle("YA", ERenderAPI::OpenGL, "Apple M5");
    const std::string vk  = runtimeWindowTitle("YA", ERenderAPI::Vulkan, "Apple M5");
    EXPECT_NE(gl, vk);
    EXPECT_NE(gl.find("OpenGL"), std::string::npos);
    EXPECT_NE(vk.find("Vulkan"), std::string::npos);
}

} // namespace ya
