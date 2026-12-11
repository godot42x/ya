#include "RHI/Core/CommandBuffer.h"
#include "RHI/Core/DescriptorSet.h"
#include "RHI/Core/ImageResource.h"
#include "RHI/Core/Pipeline.h"
#include "RHI/Core/RenderPass.h"
#include "RHI/Core/TextureCreateInfo.h"
#include "RHI/NativeWindow.h"
#include "RHI/Render.h"
#include "RHI/Shader.h"
#include "RHI/ShaderSlang/Processor.h"

#include <gtest/gtest.h>

#include <array>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <system_error>
#include <vector>

#if YA_HAVE_GL_BACKEND
    #include "GLPipeline.h"
    #include "GLRender.h"
    #include "OpenGLImage.h"
    #include "OpenGLSampler.h"
    #include "glad/glad.h"
    #include "GLTestSupport.h"
#endif

namespace ya
{

#if YA_HAVE_GL_BACKEND

namespace
{

constexpr uint32_t kSize = 256;
using Pixel = std::array<int, 4>;

/// A palette of four float32x4 texels: the shape a skinning palette has, read a texel at a time.
/// The fragment stage turns the texel into a vertical band, so one frame proves all four arrived in
/// the order they were written.
const char* kPaletteModule = R"([[vk::binding(0, 0)]] Texture2D<float4> uPalette;

struct VSOutput
{
    float4 position : SV_Position;
};

[shader("vertex")]
VSOutput vertMain(uint vertexId : SV_VertexID)
{
    float2 corner = vertexId == 0 ? float2(-1.0, -1.0) : (vertexId == 1 ? float2(3.0, -1.0) : float2(-1.0, 3.0));
    VSOutput output;
    output.position = float4(corner, 0.0, 1.0);
    return output;
}

[shader("fragment")]
float4 fragMain(VSOutput input) : SV_Target
{
    int texel = min(int(input.position.x) / 64, 3);
    return uPalette.Load(int3(texel, 0, 0));
}
)";

const std::array<std::array<float, 4>, 4> kTexels{{
    {1.0f, 0.25f, 0.0f, 1.0f},
    {0.2f, 0.4f, 0.8f, 1.0f},
    {128.0f / 255.0f, 128.0f / 255.0f, 128.0f / 255.0f, 1.0f},
    {0.0f, 1.0f, 0.0f, 1.0f},
}};

bool createGLWindow(SDLNativeWindow& window, const char* title)
{
    if (!window.init()) {
        return false;
    }
    return window.recreate(WindowCreateInfo{
        .renderAPI = ERenderAPI::OpenGL,
        .title     = title,
        .width     = 64,
        .height    = 64,
    });
}

std::vector<unsigned char> readTextureRGBA(const IImage& image, uint32_t size)
{
    std::vector<unsigned char> pixels(static_cast<std::size_t>(size) * size * 4, 0);
    const auto*                glImage = static_cast<const OpenGLImage*>(&image);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(glImage->glTarget(), glImage->glHandle());
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glGetTexImage(glImage->glTarget(), 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
    return pixels;
}

class GLFloatImageTest : public ::testing::Test
{
  protected:
    void SetUp() override
    {
        ASSERT_TRUE(createGLWindow(_window, "GLFloatImageTest"));

        std::error_code error;
        _root = std::filesystem::temp_directory_path(error) / "ya-gl-float-image";
        ASSERT_FALSE(error) << error.message();
        std::filesystem::remove_all(_root, error);
        std::filesystem::create_directories(_root / "cache", error);
        ASSERT_FALSE(error) << error.message();
        std::ofstream module(_root / "FloatPalette.slang", std::ios::binary | std::ios::trunc);
        ASSERT_TRUE(module.good());
        module << kPaletteModule;
        module.close();

        RenderCreateInfo ci;
        ci.renderAPI = ERenderAPI::OpenGL;
        ci.startupSurfaces.push_back(StartupSurfaceDesc{
            .surface     = &_window,
            .swapchainCI = SwapchainCreateInfo{.bVsync = false},
        });
        _render.reset(IRender::create(ci));
        ASSERT_NE(_render, nullptr);
        _storage = std::make_shared<ShaderStorage>(ShaderProcessorFactory()
                                                       .withShaderStoragePath(_root.generic_string())
                                                       .withCachedStoragePath((_root / "cache").generic_string())
                                                       .withProcessorFactory(&::ya::shader_slang::makeProcessor)
                                                       .FactoryNew());
        _render->setShaderStorage(_storage);
        ASSERT_TRUE(_render->init(ci));
        ASSERT_TRUE(ya::test::loadGLEntryPoints());

        IRenderResourceFactory* factory = _render->getResourceFactory();
        ASSERT_NE(factory, nullptr);

        _target = createImageResource(*_render, ImageResourceCreateInfo{
                                                    .label  = "GLFloatImageTarget",
                                                    .width  = kSize,
                                                    .height = kSize,
                                                    .format = EFormat::R8G8B8A8_UNORM,
                                                    .usage  = static_cast<EImageUsage::T>(EImageUsage::ColorAttachment | EImageUsage::TransferSrc),
                                                });
        ASSERT_NE(_target, nullptr);
        ASSERT_TRUE(_target->isValid());

        _palette = createImageResource(*_render, ImageResourceCreateInfo{
                                                    .label  = "GLFloatImagePalette",
                                                    .width  = static_cast<uint32_t>(kTexels.size()),
                                                    .height = 1,
                                                    .format = EFormat::R32G32B32A32_SFLOAT,
                                                    .usage  = static_cast<EImageUsage::T>(EImageUsage::Sampled | EImageUsage::TransferDst),
                                                });
        ASSERT_NE(_palette, nullptr);
        ASSERT_TRUE(_palette->isValid());

        _sampler = factory->createSampler(SamplerDesc{
            .label     = "GLFloatImageSampler",
            .minFilter = EFilter::Nearest,
            .magFilter = EFilter::Nearest,
        });
        ASSERT_NE(_sampler, nullptr);

        _dsl = IDescriptorSetLayout::create(_render.get(), DescriptorSetLayoutDesc{
                                                                .label    = "GLFloatImage_DSL",
                                                                .bindings = {{.binding        = 0,
                                                                              .descriptorType = EPipelineDescriptorType::CombinedImageSampler,
                                                                              .descriptorCount = 1,
                                                                              .stageFlags     = EShaderStage::Fragment}},
                                                            });
        ASSERT_NE(_dsl, nullptr);
        _pool = IDescriptorPool::create(_render.get(), DescriptorPoolCreateInfo{
                                                           .label   = "GLFloatImage_Pool",
                                                           .maxSets = 1,
                                                           .poolSizes = {{.type = EPipelineDescriptorType::CombinedImageSampler, .descriptorCount = 1}},
                                                       });
        ASSERT_NE(_pool, nullptr);
        _set = _pool->allocateDescriptorSets(_dsl);
        ASSERT_TRUE(static_cast<bool>(_set));
        _render->getDescriptorHelper()->updateDescriptorSets({IDescriptorSetHelper::writeOneImage(
            _set, 0, _palette->getImageView(), _sampler.get())});
    }

    void TearDown() override
    {
        _set = {};
        _pool.reset();
        _dsl.reset();
        _sampler.reset();
        _palette.reset();
        _target.reset();
        if (_render != nullptr) {
            _render->destroy();
            _render.reset();
        }
        _window.destroy();
        std::error_code error;
        std::filesystem::remove_all(_root, error);
    }

    void uploadPalette()
    {
        ASSERT_TRUE(writeImageRegion(*_render, *_palette, 0, 0, static_cast<uint32_t>(kTexels.size()), 1, kTexels.data()));
    }

    std::shared_ptr<GLGraphicsPipeline> createPipeline()
    {
        GraphicsPipelineCreateInfo ci{};
        ci.primitiveType               = EPrimitiveType::TriangleList;
        ci.rasterizationState.cullMode = ECullMode::None;
        ci.shaderDesc.shaderName       = "FloatPalette.slang";
        ci.pipelineLayout              = _layout.get();

        gl::FProgramFailure                 failure;
        std::shared_ptr<GLGraphicsPipeline> pipeline = GLGraphicsPipeline::createFromDesc(_render.get(), ci, &failure);
        EXPECT_NE(pipeline, nullptr) << "GL program '" << failure.label << "': "
                                     << gl::programFailureName(failure.code) << " -- " << failure.detail;
        return pipeline;
    }

    std::vector<unsigned char> drawFrame(IGraphicsPipeline& pipeline)
    {
        std::vector<std::shared_ptr<CommandBuffer>> buffers;
        _render->allocateCommandBuffers(1, buffers);
        if (buffers.empty()) {
            return {};
        }
        pipeline.beginFrame();

        CommandBuffer& command = *buffers.front();
        _render->beginRecordedFrame();
        if (!command.begin()) {
            return {};
        }
        RenderingInfo rendering;
        rendering.attachments.renderArea = Rect2D{.pos = glm::vec2(0.0f), .extent = glm::vec2(kSize, kSize)};
        rendering.attachments.colors.push_back(RenderAttachment{
            .image      = _target->getImage(),
            .imageView  = _target->getImageView(),
            .loadOp     = EAttachmentLoadOp::Clear,
            .storeOp    = EAttachmentStoreOp::Store,
            .clearValue = ClearValue(0.0f, 0.0f, 0.0f, 1.0f),
        });
        command.beginRendering(rendering);
        command.setViewport(0.0f, 0.0f, static_cast<float>(kSize), static_cast<float>(kSize), 0.0f, 1.0f);
        command.bindPipeline(&pipeline);
        command.bindDescriptorSets(_layout.get(), 0, {_set}, {});
        command.draw(3, 1, 0, 0);
        command.endRendering(rendering);
        if (!command.end()) {
            return {};
        }
        _render->waitIdle();
        return readTextureRGBA(*_target->getImage(), kSize);
    }

    static Pixel pixelAt(const std::vector<unsigned char>& pixels, uint32_t x, uint32_t y)
    {
        const std::size_t at = (static_cast<std::size_t>(y) * kSize + x) * 4;
        return Pixel{pixels[at], pixels[at + 1], pixels[at + 2], pixels[at + 3]};
    }

    std::filesystem::path          _root;
    SDLNativeWindow                _window;
    std::unique_ptr<IRender>       _render;
    std::shared_ptr<ShaderStorage> _storage;
    std::shared_ptr<ImageResource> _target;
    std::shared_ptr<ImageResource> _palette;
    std::shared_ptr<Sampler>       _sampler;
    std::shared_ptr<IDescriptorSetLayout> _dsl;
    std::shared_ptr<IDescriptorPool>       _pool;
    DescriptorSetHandle                    _set{};
    std::shared_ptr<IPipelineLayout>       _layout;
};

} // namespace

/// A float32 image is writable in place and readable back byte for byte: round-tripping the four
/// texels through the driver is what proves the upload path, not the picture.
TEST_F(GLFloatImageTest, WritesFloat32TexelsAndReadsThemBackUnchanged)
{
    uploadPalette();
    _render->waitIdle();

    const auto* glImage = static_cast<const OpenGLImage*>(_palette->getImage());
    std::array<float, 16> readBack{};
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(glImage->glTarget(), glImage->glHandle());
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glGetTexImage(glImage->glTarget(), 0, GL_RGBA, GL_FLOAT, readBack.data());

    const float* written = reinterpret_cast<const float*>(kTexels.data());
    for (size_t i = 0; i < readBack.size(); ++i) {
        EXPECT_EQ(readBack[i], written[i]) << "texel value " << i << " changed on the way through";
    }
}

/// Half-float uploads are half floats, not full floats: the bytes are decoded by the format's
/// upload type, so a value above 1 (linear radiance has no ceiling) comes back as itself. The same
/// image would read garbage if GL_FLOAT were passed for this format's channels.
TEST_F(GLFloatImageTest, ReadsHalfFloatUploadsAsHalfFloatsIncludingValuesAboveOne)
{
    constexpr uint16_t halfOne  = 0x3C00;
    constexpr uint16_t halfTwo  = 0x4000;
    constexpr uint16_t halfFour = 0x4400;
    constexpr uint16_t halfHalf = 0x3800;
    const std::array<std::array<uint16_t, 4>, 4> texels{{
        {halfOne, halfTwo, halfFour, halfHalf},
        {halfHalf, halfFour, halfTwo, halfOne},
        {halfTwo, halfTwo, halfTwo, halfTwo},
        {halfFour, halfHalf, halfOne, halfOne},
    }};

    auto image = createImageResource(*_render, ImageResourceCreateInfo{
                                                    .label      = "GLFloatImageHalf",
                                                    .width      = static_cast<uint32_t>(texels.size()),
                                                    .height     = 1,
                                                    .format     = EFormat::R16G16B16A16_SFLOAT,
                                                    .usage      = static_cast<EImageUsage::T>(
                                                        EImageUsage::Sampled | EImageUsage::TransferDst),
                                                    .layerCount = 1,
                                                });
    ASSERT_NE(image, nullptr);
    ASSERT_TRUE(image->isValid());
    ASSERT_TRUE(writeImageRegion(*_render, *image, 0, 0, static_cast<uint32_t>(texels.size()), 1,
                                 texels.data()));
    _render->waitIdle();

    const auto*          glImage = static_cast<const OpenGLImage*>(image->getImage());
    std::array<float, 16> readBack{};
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(glImage->glTarget(), glImage->glHandle());
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glGetTexImage(glImage->glTarget(), 0, GL_RGBA, GL_FLOAT, readBack.data());

    constexpr std::array<float, 4> decoded{1.0f, 2.0f, 4.0f, 0.5f};
    for (size_t texel = 0; texel < texels.size(); ++texel) {
        for (size_t channel = 0; channel < 4; ++channel) {
            const size_t index = texel * 4 + channel;
            const uint16_t bits = texels[texel][channel];
            const float    expected =
                bits == halfOne ? decoded[0] : bits == halfTwo ? decoded[1] : bits == halfFour ? decoded[2] : decoded[3];
            EXPECT_FLOAT_EQ(readBack[index], expected) << "half texel " << texel << " channel " << channel;
        }
    }
    EXPECT_GT(readBack[2], 1.0f) << "radiance above 1 must survive the half-float upload";
}

/// The same image, sampled by a program: each band must be the texel that was written for it. A
/// format that mapped to the wrong channel order or the wrong component count would still draw
/// something -- this is the assertion that says which something.
TEST_F(GLFloatImageTest, SamplesFloat32TexelsInTheOrderTheyWereWritten)
{
    uploadPalette();
    _layout = IPipelineLayout::create(_render.get(), "GLFloatImage_Layout", {}, {_dsl});
    ASSERT_NE(_layout, nullptr);

    std::shared_ptr<GLGraphicsPipeline> pipeline = createPipeline();
    ASSERT_NE(pipeline, nullptr);

    const std::vector<unsigned char> pixels = drawFrame(*pipeline);
    ASSERT_EQ(pixels.size(), static_cast<std::size_t>(kSize) * kSize * 4);

    EXPECT_EQ(pixelAt(pixels, 32, 128), (Pixel{255, 64, 0, 255})) << "texel 0: 1.0, 0.25, 0.0";
    EXPECT_EQ(pixelAt(pixels, 96, 128), (Pixel{51, 102, 204, 255})) << "texel 1: 0.2, 0.4, 0.8";
    EXPECT_EQ(pixelAt(pixels, 160, 128), (Pixel{128, 128, 128, 255})) << "texel 2: 0.5 grey";
    EXPECT_EQ(pixelAt(pixels, 224, 128), (Pixel{0, 255, 0, 255})) << "texel 3: green";
}

#endif

} // namespace ya
