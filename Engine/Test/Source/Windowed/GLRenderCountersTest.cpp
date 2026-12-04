#include "Core/Profiling/RenderCounters.h"
#include "RHI/Core/CommandBuffer.h"
#include "RHI/Core/Swapchain.h"
#include "RHI/NativeWindow.h"
#include "RHI/Render.h"

#include <gtest/gtest.h>

#include <memory>
#include <vector>

#if YA_HAVE_GL_BACKEND
    #include "GLRender.h"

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

    auto* glRender = dynamic_cast<GLRender*>(render.get());
    ASSERT_NE(glRender, nullptr);
    const GLCommandSink::DrawCensus& census = glRender->sink().drawCensus();
    // The three counters answer what a blank frame cannot: these draws were recorded, none of
    // them was issued (no pipeline is bound), and each was refused under a named reason.
    EXPECT_EQ(census.recorded, 3u);
    EXPECT_EQ(census.issued, 0u);
    EXPECT_EQ(census.refused, 3u);
    // Recorded outside any pass: the census counts them as unattributed instead of blaming the
    // pass that happened to precede them, and the line carries the instance that printed it.
    EXPECT_EQ(glRender->sink().unlabelledDraws(), 3u);
    EXPECT_NE(glRender->sink().sinkInstance(), 0u);

    render->beginRecordedFrame();
    const RenderCounters reset = renderCountersSnapshot();
    EXPECT_EQ(reset.drawCount, 0u);
    EXPECT_EQ(reset.drawIndexedCount, 0u);

    render->destroy();
}

} // namespace ya

#endif
