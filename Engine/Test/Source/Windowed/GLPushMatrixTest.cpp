#include "RHI/Core/CommandBuffer.h"
#include "RHI/Core/ImageResource.h"
#include "RHI/Core/Pipeline.h"
#include "RHI/Core/RenderPass.h"
#include "RHI/NativeWindow.h"
#include "RHI/Render.h"
#include "RHI/Shader.h"
#include "RHI/ShaderSlang/Processor.h"

#include <gtest/gtest.h>

#include <array>
#include <memory>
#include <vector>

#include <glm/gtc/matrix_transform.hpp>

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

constexpr uint32_t kSize = 64;

bool createGLWindow(SDLNativeWindow& window, const char* title)
{
    if (!window.init()) {
        return false;
    }
    return window.recreate(WindowCreateInfo{
        .renderAPI = ERenderAPI::OpenGL,
        .title     = title,
        .width     = kSize,
        .height    = kSize,
    });
}

std::vector<unsigned char> readTextureRGBA(const IImage& image)
{
    std::vector<unsigned char> pixels(static_cast<std::size_t>(kSize) * kSize * 4, 0);
    const auto*                glImage = static_cast<const OpenGLImage*>(&image);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(glImage->glTarget(), glImage->glHandle());
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glGetTexImage(glImage->glTarget(), 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
    return pixels;
}

std::array<int, 4> pixelAt(const std::vector<unsigned char>& pixels, uint32_t x, uint32_t y)
{
    const std::size_t at = (static_cast<std::size_t>(y) * kSize + x) * 4;
    return std::array<int, 4>{pixels[at], pixels[at + 1], pixels[at + 2], pixels[at + 3]};
}

} // namespace

/// A matrix is the one push-constant shape where the translator's SPIR-V layout and GL's uniform
/// layout disagree: the recorder hands over glm::mat4 bytes, and the GLSL uniform is a plain mat4.
/// The program must not transpose those bytes again or the model matrix moves every vertex.
class GLPushMatrixTest : public ::testing::Test
{
  protected:
    void SetUp() override
    {
        ASSERT_TRUE(createGLWindow(_window, "GLPushMatrixTest"));

        RenderCreateInfo ci;
        ci.renderAPI = ERenderAPI::OpenGL;
        ci.startupSurfaces.push_back(StartupSurfaceDesc{
            .window      = &_window,
            .swapchainCI = SwapchainCreateInfo{.bVsync = false},
        });
        _render.reset(IRender::create(ci));
        ASSERT_NE(_render, nullptr);
        _render->setShaderStorage(makeStorage("Engine/Shader/Slang"));
        ASSERT_TRUE(_render->init(ci));
        ASSERT_TRUE(ya::test::loadGLEntryPoints());

        _layout = IPipelineLayout::create(_render.get(), "GLPushMatrixLayout",
                                          {PushConstantRange{.offset = 0, .size = sizeof(glm::mat4)}}, {});
        ASSERT_NE(_layout, nullptr);

        GraphicsPipelineCreateInfo pipelineCI{};
        pipelineCI.primitiveType               = EPrimitiveType::TriangleList;
        pipelineCI.rasterizationState.cullMode = ECullMode::None;
        pipelineCI.shaderDesc.shaderName       = "Test/PushMatrix.slang";
        pipelineCI.pipelineLayout              = _layout.get();

        gl::FProgramFailure                 failure;
        std::shared_ptr<GLGraphicsPipeline> pipeline = GLGraphicsPipeline::createFromDesc(_render.get(), pipelineCI, &failure);
        ASSERT_NE(pipeline, nullptr) << "GL program '" << failure.label << "': " << gl::programFailureName(failure.code)
                                     << " -- " << failure.detail;
        _pipeline = std::move(pipeline);

        IRenderResourceFactory* factory = _render->getResourceFactory();
        ASSERT_NE(factory, nullptr);
        _image = factory->createImage(ImageCreateInfo{
            .label       = "GLPushMatrixTarget",
            .format      = EFormat::R8G8B8A8_UNORM,
            .extent      = {.width = kSize, .height = kSize, .depth = 1},
            .mipLevels   = 1,
            .arrayLayers = 1,
            .usage       = static_cast<EImageUsage::T>(EImageUsage::ColorAttachment | EImageUsage::Sampled),
        });
        ASSERT_NE(_image, nullptr);
        _view = factory->createImageView(_image, ImageViewCreateInfo{});
        ASSERT_NE(_view, nullptr);
    }

    void TearDown() override
    {
        _pipeline.reset();
        _view.reset();
        _image.reset();
        _layout.reset();
        if (_render != nullptr) {
            _render->destroy();
            _render.reset();
        }
        _window.destroy();
    }

    static std::shared_ptr<ShaderStorage> makeStorage(const std::string& shaderRoot)
    {
        return std::make_shared<ShaderStorage>(ShaderProcessorFactory()
                                                   .withShaderStoragePath(shaderRoot)
                                                   .withCachedStoragePath("Engine/Intermediate/Shader/Slang")
                                                   .withProcessorFactory(&::ya::shader_slang::makeProcessor)
                                                   .FactoryNew());
    }

    std::vector<unsigned char> draw(const glm::mat4& model)
    {
        std::vector<std::shared_ptr<CommandBuffer>> buffers;
        _render->allocateCommandBuffers(1, buffers);
        if (buffers.empty()) {
            return {};
        }
        CommandBuffer& command = *buffers.front();
        _render->beginRecordedFrame();
        if (!command.begin()) {
            return {};
        }
        RenderingInfo rendering;
        rendering.attachments.renderArea = Rect2D{.pos = glm::vec2(0.0f), .extent = glm::vec2(kSize, kSize)};
        rendering.attachments.colors.push_back(RenderAttachment{
            .image      = _image.get(),
            .imageView  = _view.get(),
            .loadOp     = EAttachmentLoadOp::Clear,
            .storeOp    = EAttachmentStoreOp::Store,
            .clearValue = ClearValue(0.0f, 0.0f, 0.0f, 1.0f),
        });
        command.beginRendering(rendering);
        command.setViewport(0.0f, 0.0f, static_cast<float>(kSize), static_cast<float>(kSize), 0.0f, 1.0f);
        command.bindPipeline(_pipeline.get());
        command.pushConstants(_layout.get(), EShaderStage::Vertex, 0, sizeof(glm::mat4), &model);
        command.draw(3, 1, 0, 0);
        command.endRendering(rendering);
        if (!command.end()) {
            return {};
        }
        _render->waitIdle();
        return readTextureRGBA(*_image);
    }

    SDLNativeWindow                  _window;
    std::unique_ptr<IRender>         _render;
    std::shared_ptr<IImage>          _image;
    std::shared_ptr<IImageView>      _view;
    std::shared_ptr<IPipelineLayout> _layout;
    std::shared_ptr<GLGraphicsPipeline> _pipeline;
};

TEST_F(GLPushMatrixTest, TranslationMovesTheTriangleWithoutApplyingTheLayoutTwice)
{
    const glm::mat4 model = glm::translate(glm::mat4(1.0f), glm::vec3(0.5f, 0.0f, 0.0f));
    const std::vector<unsigned char> pixels = draw(model);
    ASSERT_EQ(pixels.size(), static_cast<std::size_t>(kSize) * kSize * 4);

    // Before the translation the triangle covers x in [-.5, .5]; after it, x in [0, 1]. The
    // centre of the screen's right half is inside, and the left quarter is outside.
    EXPECT_EQ(pixelAt(pixels, 48, 32)[1], 255) << "translated triangle is not at the expected place";
    EXPECT_EQ(pixelAt(pixels, 16, 32)[1], 0) << "translation leaked into the left half";
}

#endif

} // namespace ya
