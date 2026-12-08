#include "RHI/NativeWindow.h"
#include "RHI/Render.h"

#include <gtest/gtest.h>

#if YA_HAVE_GL_BACKEND
    #include "OpenGLContext.h"
    #include "glad/glad.h"
    #include "GLTestSupport.h"
#endif

namespace ya
{

#if YA_HAVE_GL_BACKEND

namespace
{

bool createGLWindow(SDLNativeWindow& window, const char* title, uint32_t width, uint32_t height)
{
    if (!window.init()) {
        return false;
    }
    return window.recreate(WindowCreateInfo{
        .renderAPI = ERenderAPI::OpenGL,
        .title     = title,
        .width     = width,
        .height    = height,
    });
}

} // namespace

/// The one fact 323 has to establish before any drawing can be believed: this
/// machine really hands out a GL context, through the window the host makes.
TEST(OpenGLContext, CreatesARealContextOnAHostWindow)
{
    SDLNativeWindow window;
    ASSERT_TRUE(createGLWindow(window, "OpenGLContextTest", 320, 240));

    OpenGLContext context;
    ASSERT_TRUE(context.create(window, /*bVSync=*/false));

    const RenderDeviceInfo info = context.getDeviceInfo();
    EXPECT_FALSE(info.name.empty()) << "GL_RENDERER must name the device";
    EXPECT_FALSE(info.apiVersion.empty()) << "GL_VERSION must be readable";
    EXPECT_GE(context.versionMajor(), 3u) << info.apiVersion;
    EXPECT_TRUE(context.supportsRequiredVersion()) << info.apiVersion;
    EXPECT_TRUE(context.isValid());
    EXPECT_EQ(context.defaultFramebuffer(), 0u);
}

/// Present is the swap, and the frame it presents is the real default
/// framebuffer: clear it, read the pixel back, then swap. A context that
/// creates but cannot present is exactly the "empty device" this task forbids
/// passing with.
TEST(OpenGLContext, ClearedDefaultFramebufferReadsBackAndPresents)
{
    SDLNativeWindow window;
    ASSERT_TRUE(createGLWindow(window, "OpenGLContextTest", 320, 240));

    OpenGLContext context;
    ASSERT_TRUE(context.create(window, /*bVSync=*/false));
    ASSERT_TRUE(context.makeCurrent());
    ASSERT_TRUE(ya::test::loadGLEntryPoints());

    int drawableWidth  = 0;
    int drawableHeight = 0;
    window.getDrawableSize(drawableWidth, drawableHeight);
    ASSERT_GT(drawableWidth, 0);
    ASSERT_GT(drawableHeight, 0);

    glViewport(0, 0, drawableWidth, drawableHeight);
    glClearColor(0.25f, 0.5f, 0.75f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);

    unsigned char pixel[4] = {0, 0, 0, 0};
    glReadPixels(drawableWidth / 2, drawableHeight / 2, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
    EXPECT_EQ(glGetError(), GLenum(GL_NO_ERROR));

    // 0.25/0.5/0.75 in 8 bits, with the +/-1 a float-to-unorm rounding may cost.
    EXPECT_NEAR(pixel[0], 64, 2);
    EXPECT_NEAR(pixel[1], 128, 2);
    EXPECT_NEAR(pixel[2], 191, 2);
    EXPECT_EQ(pixel[3], 255);

    EXPECT_TRUE(context.swapBuffers()) << "the window must be presentable";
}

/// A destroyed context releases the window for a new one. That is what a
/// backend switch (or a lost/restored device) does, so it is not an edge case.
TEST(OpenGLContext, DestroyedContextCanBeRecreatedOnTheSameWindow)
{
    SDLNativeWindow window;
    ASSERT_TRUE(createGLWindow(window, "OpenGLContextTest", 200, 150));

    {
        OpenGLContext first;
        ASSERT_TRUE(first.create(window, /*bVSync=*/false));
        first.destroy();
        EXPECT_FALSE(first.isValid());
    }

    OpenGLContext second;
    ASSERT_TRUE(second.create(window, /*bVSync=*/false));
    EXPECT_TRUE(second.isValid());
    EXPECT_TRUE(second.makeCurrent());
}

#endif // YA_HAVE_GL_BACKEND

} // namespace ya
