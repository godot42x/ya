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
    #include "glad/glad.h"
    #include "GLTestSupport.h"
#endif

namespace ya
{

#if YA_HAVE_GL_BACKEND

namespace
{

constexpr uint32_t kSize       = 64;
constexpr uint32_t kFace       = 4;
constexpr uint32_t kCubeCount  = 6;
constexpr uint32_t kLayerCount = kCubeCount * 6;

/// One cube per six layers, each cube a flat colour: the layer coordinate the shader passes selects
/// the cube, so a texture that lost its array dimension samples one colour everywhere.
const char* kCubeArrayModule = R"(
[[vk::binding(0, 0)]] TextureCubeArray<float4> uCubeArray;
[[vk::binding(0, 0)]] SamplerState uCubeSampler;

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
    // The fourth component is the cube index: cube 0 and cube 1 differ only there, so a sampled cube
    // array that ignored the layer would return one colour twice. Integer layer values, because a
    // cube map array rounds the layer to the nearest cube rather than flooring it.
    float4 first  = uCubeArray.Sample(uCubeSampler, float4(0.0, 0.0, 1.0, 0.0));
    float4 second = uCubeArray.Sample(uCubeSampler, float4(0.0, 0.0, 1.0, 1.0));
    return float4(first.r, second.r, 0.0, 1.0);
}
)";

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

/// The whole cube array in one read: layer L is face (L % 6) of cube (L / 6).
std::vector<unsigned char> readCubeArray(const IImage& image)
{
    std::vector<unsigned char> pixels(static_cast<std::size_t>(kFace) * kFace * kLayerCount * 4, 0);
    const auto*                glImage = static_cast<const OpenGLImage*>(&image);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(glImage->glTarget(), glImage->glHandle());
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glGetTexImage(glImage->glTarget(), 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
    return pixels;
}

unsigned char cubeColour(uint32_t cube)
{
    return cube == 0 ? 51 : (cube == 1 ? 204 : 128);
}

class GLCubeArrayTest : public ::testing::Test
{
  protected:
    void SetUp() override
    {
        ASSERT_TRUE(createGLWindow(_window, "GLCubeArrayTest"));

        std::error_code error;
        _root = std::filesystem::temp_directory_path(error) / "ya-gl-cube-array";
        ASSERT_FALSE(error) << error.message();
        std::filesystem::remove_all(_root, error);
        std::filesystem::create_directories(_root / "cache", error);
        ASSERT_FALSE(error) << error.message();
        {
            std::ofstream module(_root / "CubeArray.slang", std::ios::binary | std::ios::trunc);
            ASSERT_TRUE(module.good());
            module << kCubeArrayModule;
        }

        RenderCreateInfo ci;
        ci.renderAPI = ERenderAPI::OpenGL;
        ci.startupSurfaces.push_back(StartupSurfaceDesc{
            .window      = &_window,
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

        _cube = createImageResource(*_render, ImageResourceDesc{
                                                  .image    = ImageCreateInfo{
                                                      .label         = "GLCubeArray",
                                                      .format        = EFormat::R8G8B8A8_UNORM,
                                                      .extent        = {.width = kFace, .height = kFace, .depth = 1},
                                                      .mipLevels     = 1,
                                                      .arrayLayers   = kLayerCount,
                                                      .samples       = ESampleCount::Sample_1,
                                                      .usage         = static_cast<EImageUsage::T>(EImageUsage::Sampled | EImageUsage::TransferDst),
                                                      .initialLayout = EImageLayout::Undefined,
                                                      .flags         = EImageCreateFlag::CubeCompatible,
                                                  },
                                                  .defaultView = ImageViewCreateInfo{
                                                      .label          = "GLCubeArray IV",
                                                      .viewType       = EImageViewType::ViewCubeArray,
                                                      .aspectFlags    = EImageAspect::Color,
                                                      .baseMipLevel   = 0,
                                                      .levelCount     = 1,
                                                      .baseArrayLayer = 0,
                                                      .layerCount     = kLayerCount,
                                                  },
                                              });
        ASSERT_NE(_cube, nullptr);
        ASSERT_TRUE(_cube->isValid());

        _target = createImageResource(*_render, ImageResourceCreateInfo{
                                                    .label  = "GLCubeArrayTarget",
                                                    .width  = kSize,
                                                    .height = kSize,
                                                    .format = EFormat::R8G8B8A8_UNORM,
                                                    .usage  = static_cast<EImageUsage::T>(EImageUsage::ColorAttachment | EImageUsage::TransferSrc),
                                                });
        ASSERT_NE(_target, nullptr);
        ASSERT_TRUE(_target->isValid());

        _sampler = _render->getResourceFactory()->createSampler(SamplerDesc{
            .label        = "GLCubeArraySampler",
            .minFilter    = EFilter::Nearest,
            .magFilter    = EFilter::Nearest,
            .mipmapMode   = ESamplerMipmapMode::Nearest,
            .addressModeU = ESamplerAddressMode::ClampToEdge,
            .addressModeV = ESamplerAddressMode::ClampToEdge,
            .addressModeW = ESamplerAddressMode::ClampToEdge,
        });
        ASSERT_NE(_sampler, nullptr);

        _dsl = IDescriptorSetLayout::create(_render.get(), DescriptorSetLayoutDesc{
                                                                .label    = "GLCubeArray_DSL",
                                                                .bindings = {{.binding        = 0,
                                                                              .descriptorType = EPipelineDescriptorType::CombinedImageSampler,
                                                                              .descriptorCount = 1,
                                                                              .stageFlags     = EShaderStage::Fragment}},
                                                            });
        ASSERT_NE(_dsl, nullptr);
        _pool = IDescriptorPool::create(_render.get(), DescriptorPoolCreateInfo{
                                                           .label     = "GLCubeArray_Pool",
                                                           .maxSets   = 1,
                                                           .poolSizes = {{.type = EPipelineDescriptorType::CombinedImageSampler, .descriptorCount = 1}},
                                                       });
        ASSERT_NE(_pool, nullptr);
        _set = _pool->allocateDescriptorSets(_dsl);
        ASSERT_TRUE(static_cast<bool>(_set));
        _layout = IPipelineLayout::create(_render.get(), "GLCubeArray_Layout", {}, {_dsl});
        ASSERT_NE(_layout, nullptr);
        _render->getDescriptorHelper()->updateDescriptorSets(
            {IDescriptorSetHelper::writeOneImage(_set, 0, _cube->getImageView(), _sampler.get())},
            {});
    }

    void TearDown() override
    {
        _set = {};
        _pool.reset();
        _dsl.reset();
        _layout.reset();
        _sampler.reset();
        _target.reset();
        _cube.reset();
        if (_render != nullptr) {
            _render->destroy();
            _render.reset();
        }
        _window.destroy();
        std::error_code error;
        std::filesystem::remove_all(_root, error);
    }

    /// Every face of every cube, one colour per cube: a layer offset off by a face lands on another
    /// face of the same cube and still reads the right colour, so the cube boundary (layer 6) is the
    /// assertion that matters.
    void uploadCubes()
    {
        for (uint32_t layer = 0; layer < kLayerCount; ++layer) {
            std::vector<unsigned char> pixels(static_cast<std::size_t>(kFace) * kFace * 4, 0);
            for (std::size_t pixel = 0; pixel < pixels.size(); pixel += 4) {
                pixels[pixel]     = cubeColour(layer / 6);
                pixels[pixel + 3] = 255;
            }
            ASSERT_TRUE(writeImageRegion(*_render, *_cube, 0, 0, kFace, kFace, pixels.data(), layer, 1))
                << "layer " << layer;
        }
        _render->waitIdle();
    }

    std::shared_ptr<GLGraphicsPipeline> createPipeline()
    {
        GraphicsPipelineCreateInfo ci{};
        ci.primitiveType               = EPrimitiveType::TriangleList;
        ci.rasterizationState.cullMode = ECullMode::None;
        ci.shaderDesc.shaderName       = "CubeArray.slang";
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

    static std::array<int, 4> pixelAt(const std::vector<unsigned char>& pixels, uint32_t x, uint32_t y)
    {
        const std::size_t at = (static_cast<std::size_t>(y) * kSize + x) * 4;
        return std::array<int, 4>{pixels[at], pixels[at + 1], pixels[at + 2], pixels[at + 3]};
    }

    std::filesystem::path                  _root;
    SDLNativeWindow                        _window;
    std::unique_ptr<IRender>               _render;
    std::shared_ptr<ShaderStorage>         _storage;
    std::shared_ptr<ImageResource>         _cube;
    std::shared_ptr<ImageResource>         _target;
    std::shared_ptr<Sampler>               _sampler;
    std::shared_ptr<IDescriptorSetLayout>  _dsl;
    std::shared_ptr<IDescriptorPool>       _pool;
    DescriptorSetHandle                    _set{};
    std::shared_ptr<IPipelineLayout>       _layout;
};

} // namespace

/// A cube-compatible image with more than six layers is a cube array: six faces per layer group,
/// which is the shape a point shadow takes (six faces per light). Every layer carries its own colour
/// and the shader picks the cube by the layer coordinate, so neither the allocation (layer 6 is a
/// different cube) nor the sampling (the layer selects) can pass by accident.
TEST_F(GLCubeArrayTest, AllocatesAndSamplesOneCubePerSixLayers)
{
    uploadCubes();

    const std::vector<unsigned char> layers = readCubeArray(*_cube->getImage());
    ASSERT_EQ(layers.size(), static_cast<std::size_t>(kFace) * kFace * kLayerCount * 4)
        << "a cube array reads every layer, not six faces";
    for (const uint32_t layer : {0u, 5u, 6u, 11u, 35u}) {
        const std::size_t at = static_cast<std::size_t>(layer) * kFace * kFace * 4;
        EXPECT_EQ(static_cast<int>(layers[at]), static_cast<int>(cubeColour(layer / 6)))
            << "layer " << layer << " (cube " << layer / 6 << ")";
        EXPECT_EQ(static_cast<int>(layers[at + 3]), 255) << "layer " << layer;
    }

    std::shared_ptr<GLGraphicsPipeline> pipeline = createPipeline();
    ASSERT_NE(pipeline, nullptr);
    const std::vector<unsigned char> pixels = drawFrame(*pipeline);
    ASSERT_EQ(pixels.size(), static_cast<std::size_t>(kSize) * kSize * 4);

    const std::array<int, 4> centre = pixelAt(pixels, kSize / 2, kSize / 2);
    EXPECT_NEAR(centre[0], static_cast<int>(cubeColour(0)), 2) << "cube 0 through the layer coordinate";
    EXPECT_NEAR(centre[1], static_cast<int>(cubeColour(1)), 2) << "cube 1 through the layer coordinate";
}

/// A CubeMapMemoryView carries six separate faces, but the upload request may describe them as one
/// multi-layer copy. A backend that treats the six layers as one copy repeats the first face on
/// every side. The readback names the face, so a location that lands on another side is red.
TEST_F(GLCubeArrayTest, UploadsEachCubeFaceFromItsOwnSlice)
{
    std::array<std::vector<unsigned char>, CubeFace_Count> faceBytes;
    std::array<TextureMemoryView, CubeFace_Count>          faceViews{};
    for (uint32_t face = 0; face < CubeFace_Count; ++face) {
        faceBytes[face].resize(static_cast<std::size_t>(kFace) * kFace * 4);
        for (std::size_t pixel = 0; pixel < faceBytes[face].size(); pixel += 4) {
            faceBytes[face][pixel]     = static_cast<unsigned char>(20 + face * 30);
            faceBytes[face][pixel + 1] = static_cast<unsigned char>(90 + face * 20);
            faceBytes[face][pixel + 2] = static_cast<unsigned char>(200 - face * 20);
            faceBytes[face][pixel + 3] = 255;
        }
        faceViews[face] = TextureMemoryView{
            .width    = kFace,
            .height   = kFace,
            .channels = 4,
            .format   = EFormat::R8G8B8A8_UNORM,
            .data     = faceBytes[face].data(),
            .dataSize = faceBytes[face].size(),
        };
    }

    CubeMapMemoryView memory;
    memory.label  = "GLCubeFaceUpload";
    memory.faces  = faceViews;
    const std::shared_ptr<ImageResource> uploaded = createUploadedImageResource(*_render, memory);
    ASSERT_NE(uploaded, nullptr);
    ASSERT_TRUE(uploaded->isValid());

    const auto* glImage = static_cast<const OpenGLImage*>(uploaded->getImage());
    ASSERT_NE(glImage, nullptr);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_CUBE_MAP, glImage->glHandle());
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    for (uint32_t face = 0; face < CubeFace_Count; ++face) {
        std::vector<unsigned char> pixels(static_cast<std::size_t>(kFace) * kFace * 4, 0);
        glGetTexImage(GL_TEXTURE_CUBE_MAP_POSITIVE_X + face, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
        EXPECT_EQ(static_cast<int>(pixels[0]), static_cast<int>(20 + face * 30)) << "face " << face;
        EXPECT_EQ(static_cast<int>(pixels[1]), static_cast<int>(90 + face * 20)) << "face " << face;
        EXPECT_EQ(static_cast<int>(pixels[2]), static_cast<int>(200 - face * 20)) << "face " << face;
    }
}

#endif

} // namespace ya
