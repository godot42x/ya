#include "Core/Profiling/RenderCounters.h"
#include "RHI/Core/CommandBuffer.h"
#include "RHI/Core/Swapchain.h"
#include "RHI/NativeWindow.h"
#include "RHI/Render.h"

#include <gtest/gtest.h>

#include <memory>
#include <vector>

#if YA_HAVE_GL_BACKEND

namespace ya
{

namespace
{

bool createGLWindow(SDLNativeWindow& window)
{
    if (!window.init())
    {
        return false;
    }
    return window.recreate(WindowCreateInfo{
        .renderAPI = ERenderAPI::OpenGL,
        .title     = "GLRenderCountersTest",
        .width     = 160,
        .height    = 120,
    });
}

} // namespace

/// The counters answer "did this backend record work", which is why they are bumped where the
/// command is replayed and not where it is issued. A stream of draw commands with no pipeline
/// bound is therefore counted by both backends and issued by neither.
TEST(GLRenderCounters, CountsWhatTheFrameRecordsAndResetsAtTheBoundary)
{
    SDLNativeWindow window;
    ASSERT_TRUE(createGLWindow(window));

    RenderCreateInfo ci;
    ci.renderAPI = ERenderAPI::OpenGL;
    ci.startupSurfaces.push_back(StartupSurfaceDesc{
        .window      = &window,
        .swapchainCI = SwapchainCreateInfo{.bVsync = false},
    });
    std::unique_ptr<IRender> render{IRender::create(ci)};
    ASSERT_NE(render, nullptr);
    ASSERT_TRUE(render->init(ci));

    std::vector<std::shared_ptr<CommandBuffer>> buffers;
    render->allocateCommandBuffers(1, buffers);
    ASSERT_EQ(buffers.size(), 1u);
    CommandBuffer& cmd = *buffers.front();

    render->beginRecordedFrame();
    ASSERT_TRUE(cmd.begin());
    cmd.draw(3, 1, 0, 0);
    cmd.draw(6, 1, 0, 0);
    cmd.drawIndexed(3, 1, 0, 0, 0);
    ASSERT_TRUE(cmd.end());

    const RenderCounters recorded = renderCountersSnapshot();
    EXPECT_EQ(recorded.drawCount, 2u);
    EXPECT_EQ(recorded.drawIndexedCount, 1u);

    render->beginRecordedFrame();
    const RenderCounters reset = renderCountersSnapshot();
    EXPECT_EQ(reset.drawCount, 0u);
    EXPECT_EQ(reset.drawIndexedCount, 0u);

    render->destroy();
}

} // namespace ya

#endif
