#include "Render2D/ScreenDraw.h"
#include "Render2D/ScreenDrawList.h"
#include "RHI/Core/CommandBuffer.h"
#include "RHI/Core/RenderingInfoUtils.h"
#include "RHI/Core/Image.h"
#include "RHI/Backend/TextureLibrary.h"
#include "RHI/Core/RenderResourceFactory.h"
#include "RHI/NativeWindow.h"
#include "RHI/RenderDefines.h"
#include "RHI/Render.h"
#include "RHI/Shader.h"
#include "RHI/ShaderSlang/Processor.h"

#include <gtest/gtest.h>
#include <array>
#include <memory>
#include <vector>

#if YA_HAVE_GL_BACKEND
    #include "GLPipeline.h"
    #include "OpenGLImage.h"
    #include "glad/glad.h"
    #include "GLTestSupport.h"
#endif

namespace ya
{
#if YA_HAVE_GL_BACKEND

namespace
{
constexpr uint32_t kSize = 128;

bool createGLWindow(SDLNativeWindow& window)
{
    if (!window.init()) {
        return false;
    }
    return window.recreate(WindowCreateInfo{
        .renderAPI = ERenderAPI::OpenGL,
        .title     = "SceneHudCompositionGLTest",
        .width     = 320,
        .height    = 240,
    });
}

std::shared_ptr<ShaderStorage> makeStorage()
{
    return std::make_shared<ShaderStorage>(ShaderProcessorFactory()
                                               .withShaderStoragePath("Engine/Shader/Slang")
                                               .withCachedStoragePath("Engine/Intermediate/Shader/Slang")
                                               .withProcessorFactory(&::ya::shader_slang::makeProcessor)
                                               .FactoryNew());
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

/// The scene viewport and the screen-space viewport are two contracts on one frame. A 3D triangle
/// drawn through the real RHI viewport path must keep its apex at the top of the image, and a HUD
/// sprite drawn by ScreenDraw in the same frame must keep its top-left origin. Screen-only tests
/// cannot see the first half of that statement, and a scene-only capture cannot see the second.
TEST(SceneHudCompositionGL, SceneAndHudAgreeInOneFrame)
{
    SDLNativeWindow window;
    ASSERT_TRUE(createGLWindow(window));

    RenderCreateInfo ci;
    ci.renderAPI = ERenderAPI::OpenGL;
    ci.startupSurfaces.push_back(StartupSurfaceDesc{
        .surface     = &window,
        .swapchainCI = SwapchainCreateInfo{.bVsync = false},
    });
    std::unique_ptr<IRender> render{IRender::create(ci)};
    ASSERT_NE(render, nullptr);
    render->setShaderStorage(makeStorage());
    ASSERT_TRUE(render->init(ci));
    ASSERT_TRUE(ya::test::loadGLEntryPoints());

    TextureLibrary::get().init(render.get());

    auto* factory = render->getResourceFactory();
    ASSERT_NE(factory, nullptr);

    auto image = factory->createImage(ImageCreateInfo{
        .label       = "SceneHudCompositionTarget",
        .format      = EFormat::R8G8B8A8_UNORM,
        .extent      = {.width = kSize, .height = kSize, .depth = 1},
        .mipLevels   = 1,
        .arrayLayers = 1,
        .usage       = static_cast<EImageUsage::T>(EImageUsage::ColorAttachment | EImageUsage::Sampled),
    });
    ASSERT_NE(image, nullptr);
    auto view = factory->createImageView(image, ImageViewCreateInfo{});
    ASSERT_NE(view, nullptr);

    GraphicsPipelineCreateInfo pipelineCI{};
    pipelineCI.primitiveType               = EPrimitiveType::TriangleList;
    pipelineCI.rasterizationState.cullMode = ECullMode::None;
    pipelineCI.pipelineRenderingInfo.colorAttachmentFormats = {EFormat::R8G8B8A8_UNORM};
    pipelineCI.shaderDesc.shaderName = "Test/RhiTriangle.slang";

    gl::FProgramFailure                 failure;
    std::shared_ptr<GLGraphicsPipeline> scenePipeline = GLGraphicsPipeline::createFromDesc(render.get(), pipelineCI, &failure);
    ASSERT_NE(scenePipeline, nullptr) << failure.detail;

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

    const auto beginTargetRendering = [&](EAttachmentLoadOp::T loadOp, const ClearValue& clearValue) {
        RenderingInfo rendering;
        rendering.attachments.renderArea = Rect2D{.pos = glm::vec2(0.0f), .extent = glm::vec2(kSize, kSize)};
        rendering.attachments.colors.push_back(RenderAttachment{
            .image      = image.get(),
            .imageView  = view.get(),
            .loadOp     = loadOp,
            .storeOp    = EAttachmentStoreOp::Store,
            .clearValue = clearValue,
        });
        cmd.beginRendering(rendering);
        return rendering;
    };

    {
        const RenderingInfo rendering = beginTargetRendering(EAttachmentLoadOp::Clear, ClearValue(0.05f, 0.05f, 0.15f, 1.0f));
        setSceneViewport(cmd, kSize, kSize);
        cmd.bindPipeline(scenePipeline.get());
        cmd.draw(3, 1, 0, 0);
        cmd.endRendering(rendering);
    }

    {
        const RenderingInfo rendering = beginTargetRendering(EAttachmentLoadOp::Load, ClearValue::black());
        ScreenDrawList list;
        list.makeSprite(glm::vec3(20.0f, 20.0f, 0.0f), glm::vec2(24.0f), nullptr, glm::vec4(0.0f, 1.0f, 0.0f, 1.0f));
        const auto stats = recorder.record(list, ScreenDrawTarget{
            .cmd         = &cmd,
            .width       = kSize,
            .height      = kSize,
            .colorFormat = EFormat::R8G8B8A8_UNORM,
        });
        EXPECT_GT(stats.screenIndexCount, 0u);
        cmd.endRendering(rendering);
    }

    ASSERT_TRUE(cmd.end());
    render->waitIdle();

    const auto pixels = readRGBA(*image);
    const auto pixelAt = [&pixels](uint32_t x, uint32_t y) {
        const size_t i = (static_cast<size_t>(y) * kSize + x) * 4;
        return std::array<int, 4>{pixels[i], pixels[i + 1], pixels[i + 2], pixels[i + 3]};
    };

    const auto orangeCountInRow = [&pixelAt](uint32_t y) {
        uint32_t count = 0;
        for (uint32_t x = 0; x < kSize; ++x) {
            const auto p = pixelAt(x, y);
            if (p[0] > 180 && p[1] > 20 && p[1] < 130 && p[2] < 60) {
                ++count;
            }
        }
        return count;
    };

    // The 3D image stores row 0 at the top of the picture; the screen-space HUD is drawn
    // top-down into the same target. The triangle's apex is at image top-centre and its base at
    // the bottom; the HUD sprite is at the top-left corner. If either path mirrors rows, the row
    // widths invert or the sprite moves to the bottom-left.
    const auto apex = pixelAt(kSize / 2, 20);
    EXPECT_GT(apex[0], 200) << "the 3D apex must be near the top of the image";
    EXPECT_LT(apex[1], 120);
    EXPECT_LT(apex[2], 40);

    const uint32_t topRowOrange    = orangeCountInRow(20);
    const uint32_t bottomRowOrange = orangeCountInRow(kSize - 20);
    EXPECT_GT(topRowOrange, 0u);
    EXPECT_GT(bottomRowOrange, topRowOrange * 2u)
        << "the triangle must be narrow at the top and wide at the bottom; a mirrored scene viewport inverts this";

    const auto bottomCentre = pixelAt(kSize / 2, kSize - 8);
    EXPECT_LT(bottomCentre[0], 40) << "the 3D triangle must not put its apex at the bottom";
    EXPECT_LT(bottomCentre[1], 40);

    const auto hudTopLeft = pixelAt(24, 24);
    EXPECT_LT(hudTopLeft[0], 40) << "the HUD sprite must be at the top-left, not the bottom-left";
    EXPECT_GT(hudTopLeft[1], 200);
    EXPECT_LT(hudTopLeft[2], 40);

    const auto hudBottomLeft = pixelAt(24, kSize - 12);
    EXPECT_FALSE(hudBottomLeft[1] > 200) << "the HUD sprite must not also appear at the bottom-left";

    recorder.destroy();
    pipelines.destroy();
    TextureLibrary::get().shutdown();
    render->destroy();
}

#endif
} // namespace ya
