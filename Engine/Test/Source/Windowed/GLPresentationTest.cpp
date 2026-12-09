#include "GLRenderSurfaceContext.h"
#include "RHI/Core/CommandBuffer.h"
#include "RHI/Core/ImageResource.h"
#include "RHI/Core/RenderResourceFactory.h"
#include "RHI/Core/Swapchain.h"
#include "RHI/NativeWindow.h"
#include "RHI/Render.h"
#include "RHI/Shader.h"
#include "RHI/ShaderSlang/Processor.h"

#include <gtest/gtest.h>
#include <array>
#include <memory>
#include <vector>

#if YA_HAVE_GL_BACKEND
    #include "glad/glad.h"
    #include "GLTestSupport.h"
#endif

#if YA_HAVE_GL_BACKEND

namespace ya
{

namespace
{

bool createGLWindow(SDLNativeWindow& window)
{
    if (!window.init()) {
        return false;
    }
    return window.recreate(WindowCreateInfo{
        .renderAPI = ERenderAPI::OpenGL,
        .title     = "GLPresentationTest",
        .width     = 320,
        .height    = 240,
    });
}

} // namespace

TEST(GLPresentation, SurfaceBuildsAndPresentsAnOffscreenImage)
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
    ASSERT_TRUE(ya::test::loadGLEntryPoints());
    auto storage = std::make_shared<ShaderStorage>(ShaderProcessorFactory()
                                                       .withShaderStoragePath("Engine/Shader/Slang")
                                                       .withCachedStoragePath("Engine/Intermediate/Shader/Slang")
                                                       .withProcessorFactory(&::ya::shader_slang::makeProcessor)
                                                       .FactoryNew());
    render->setShaderStorage(storage);

    auto* factory = render->getResourceFactory();
    ASSERT_NE(factory, nullptr);

    const SurfaceId id = render->createSurfaceContext(window, SwapchainCreateInfo{.bVsync = false});
    ASSERT_TRUE(id.valid());
    auto* surface = dynamic_cast<GLRenderSurfaceContext*>(render->findSurface(id));
    ASSERT_NE(surface, nullptr);

    std::vector<std::shared_ptr<ImageResource>> images;
    ASSERT_TRUE(surface->buildPresentationImages(*factory, "Test", images));
    ASSERT_EQ(images.size(), 1u);
    ASSERT_NE(images.front(), nullptr);
    EXPECT_TRUE(images.front()->isValid());

    const Extent2D extent = surface->getSwapchain()->getExtent();
    EXPECT_EQ(images.front()->getExtent().width, extent.width);
    EXPECT_EQ(images.front()->getExtent().height, extent.height);
    EXPECT_EQ(images.front()->getFormat(), surface->getSwapchain()->getFormat());

    // Clear the offscreen image, present it, and read the drawable's front buffer: this is
    // the one part of the presentation path a graph test cannot see.
    std::vector<std::shared_ptr<CommandBuffer>> buffers;
    render->allocateCommandBuffers(1, buffers);
    ASSERT_EQ(buffers.size(), 1u);
    CommandBuffer& cmd = *buffers.front();
    render->beginRecordedFrame();
    ASSERT_TRUE(cmd.begin());
    RenderingInfo rendering;
    rendering.attachments.renderArea = Rect2D{.pos = glm::vec2(0.0f), .extent = glm::vec2(extent.width, extent.height)};
    rendering.attachments.colors.push_back(RenderAttachment{
        .image      = images.front()->getImage(),
        .imageView  = images.front()->getImageView(),
        .loadOp     = EAttachmentLoadOp::Clear,
        .storeOp    = EAttachmentStoreOp::Store,
        .clearValue = ClearValue(0.0f, 1.0f, 0.0f, 1.0f),
    });
    cmd.beginRendering(rendering);
    cmd.endRendering(rendering);
    ASSERT_TRUE(cmd.end());
    render->waitIdle();
    ASSERT_TRUE(surface->present(0).isPresented());
    glFinish();
    glReadBuffer(GL_FRONT);
    std::array<unsigned char, 4> pixel{};
    glReadPixels(1, 1, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel.data());
    EXPECT_EQ(pixel[0], 0);
    EXPECT_EQ(pixel[1], 255);
    EXPECT_EQ(pixel[2], 0);
    EXPECT_EQ(pixel[3], 255);

    images.clear();
    render->destroy();
}

} // namespace ya

#endif
