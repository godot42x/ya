#include "Render2D/ScreenDraw.h"
#include "Render2D/ScreenDrawList.h"
#include "RHI/Core/CommandBuffer.h"
#include "RHI/Core/Image.h"
#include "RHI/Backend/TextureLibrary.h"
#include "RHI/Core/RenderResourceFactory.h"
#include "RHI/NativeWindow.h"
#include "RHI/Render.h"
#include "RHI/Shader.h"
#include "RHI/ShaderSlang/Processor.h"

#include <gtest/gtest.h>
#include <array>
#include <vector>

#if YA_HAVE_GL_BACKEND
    #include "OpenGLImage.h"
    #include "glad/glad.h"
    #include "GLTestSupport.h"
#endif

namespace ya
{
#if YA_HAVE_GL_BACKEND

namespace
{
constexpr uint32_t kSize = 64;

bool createGLWindow(SDLNativeWindow& window)
{
    if (!window.init()) {
        return false;
    }
    return window.recreate(WindowCreateInfo{
        .renderAPI = ERenderAPI::OpenGL,
        .title     = "ScreenDrawGLTest",
        .width     = 320,
        .height    = 240,
    });
}

std::vector<unsigned char> readRGBA(const IImage& image)
{
    std::vector<unsigned char> pixels(kSize * kSize * 4, 0);
    const auto* glImage = static_cast<const OpenGLImage*>(&image);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(glImage->glTarget(), glImage->glHandle());
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glGetTexImage(glImage->glTarget(), 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
    return pixels;
}
} // namespace

TEST(ScreenDrawGL, RedQuadReachesOffscreenTarget)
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
    TextureLibrary::get().init(render.get());

    auto image = factory->createImage(ImageCreateInfo{
        .label       = "ScreenDrawGLTarget",
        .format      = EFormat::R8G8B8A8_UNORM,
        .extent      = {.width = kSize, .height = kSize, .depth = 1},
        .mipLevels   = 1,
        .arrayLayers = 1,
        .usage       = static_cast<EImageUsage::T>(EImageUsage::ColorAttachment | EImageUsage::Sampled),
    });
    ASSERT_NE(image, nullptr);
    auto view = factory->createImageView(image, ImageViewCreateInfo{});
    ASSERT_NE(view, nullptr);

    ScreenDrawPipelines pipelines;
    pipelines.init(render.get());
    ScreenDrawRecorder recorder;
    recorder.init(pipelines);
    recorder.prepare(EFormat::R8G8B8A8_UNORM, EFormat::Undefined);

    std::vector<std::shared_ptr<CommandBuffer>> buffers;
    render->allocateCommandBuffers(1, buffers);
    ASSERT_EQ(buffers.size(), 1u);
    CommandBuffer& cmd = *buffers.front();
    render->beginRecordedFrame();
    ASSERT_TRUE(cmd.begin());

    RenderingInfo rendering;
    rendering.attachments.renderArea = Rect2D{.pos = glm::vec2(0.0f), .extent = glm::vec2(kSize, kSize)};
    rendering.attachments.colors.push_back(RenderAttachment{
        .image      = image.get(),
        .imageView  = view.get(),
        .loadOp     = EAttachmentLoadOp::Clear,
        .storeOp    = EAttachmentStoreOp::Store,
        .clearValue = ClearValue(0.0f, 0.0f, 0.0f, 1.0f),
    });
    cmd.beginRendering(rendering);

    ScreenDrawList list;
    list.makeSprite(glm::vec3(0.0f), glm::vec2(static_cast<float>(kSize)), nullptr, glm::vec4(1.0f, 0.0f, 0.0f, 1.0f));
    list.pushClipRect(Rect2D{.pos = glm::vec2(0.0f), .extent = glm::vec2(8.0f)});
    list.makeSprite(glm::vec3(0.0f), glm::vec2(static_cast<float>(kSize)), nullptr, glm::vec4(0.0f, 1.0f, 0.0f, 1.0f));
    list.popClipRect();
    const auto stats = recorder.record(list, ScreenDrawTarget{
        .cmd         = &cmd,
        .width       = kSize,
        .height      = kSize,
        .colorFormat = EFormat::R8G8B8A8_UNORM,
    });
    EXPECT_GT(stats.screenIndexCount, 0u);

    cmd.endRendering(rendering);
    ASSERT_TRUE(cmd.end());
    render->waitIdle();

    const auto pixels = readRGBA(*image);
    const auto pixelAt = [&pixels](uint32_t x, uint32_t y) {
        const size_t i = (static_cast<size_t>(y) * kSize + x) * 4;
        return std::array<int, 4>{pixels[i], pixels[i + 1], pixels[i + 2], pixels[i + 3]};
    };
    const auto center = pixelAt(kSize / 2, kSize / 2);
    EXPECT_EQ(center[0], 255);
    EXPECT_EQ(center[1], 0);
    EXPECT_EQ(center[2], 0);
    EXPECT_EQ(center[3], 255);

    // ScreenDraw's input space is top-left origin and so is the target image's, so the clipped
    // green pass belongs in the image's first rows. glGetTexImage returns row 0 first, and that
    // row is the image's row 0: the pass's viewport is the reversed one, which is what leaves the
    // picture top at GL's bottom. A scissor that flipped the row anyway would clip the other half
    // of the target -- every fragment of a top-anchored HUD would land outside it.
    const auto topLeft = pixelAt(4, 4);
    EXPECT_EQ(topLeft[0], 0);
    EXPECT_EQ(topLeft[1], 255);
    EXPECT_EQ(topLeft[2], 0);
    EXPECT_EQ(topLeft[3], 255);
    const auto bottomLeft = pixelAt(4, kSize - 4);
    EXPECT_EQ(bottomLeft[0], 255);
    EXPECT_EQ(bottomLeft[1], 0);
    EXPECT_EQ(bottomLeft[2], 0);
    EXPECT_EQ(bottomLeft[3], 255);

    recorder.destroy();
    pipelines.destroy();
    TextureLibrary::get().shutdown();
    render->destroy();
}

#endif
} // namespace ya
