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
#include "Render3D/Common/SceneSkinningCache.h"
#include "Render3D/SceneRenderData.h"
#include "Scene/Core/Scene.h"

#include <gtest/gtest.h>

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

constexpr uint32_t kSize = 64;

/// A skinned vertex's position, routed through the shipped `Common/Skinning.slang` in the vertex
/// stage -- the stage the production skinning set is declared for. The matrix under test is a shear,
/// whose transpose gives a different position, so a transposed read cannot pass this frame.
const char* kSkinnedModule = R"(#include "Common/Skinning.slang"

struct VSOutput
{
    float4 position : SV_Position;
    float4 skinned : TEXCOORD0;
};

[shader("vertex")]
VSOutput vertMain(uint vertexId : SV_VertexID)
{
    float2 corner = vertexId == 0 ? float2(-1.0, -1.0) : (vertexId == 1 ? float2(3.0, -1.0) : float2(-1.0, 3.0));

    SkinningResult skinned = applySkinning(float3(1.0, 1.0, 0.0),
                                           float3(0.0, 0.0, 1.0),
                                           float3(1.0, 0.0, 0.0),
                                           0,
                                           vector<int32_t, MAX_BONE_WEIGHT_PER_VERTEX>(0, -1, -1, -1),
                                           vector<float, MAX_BONE_WEIGHT_PER_VERTEX>(1.0, 0.0, 0.0, 0.0));

    VSOutput output;
    output.position = float4(corner, 0.0, 1.0);
    output.skinned  = float4(skinned.localPos.xy * 0.25, 0.0, 1.0);
    return output;
}

[shader("fragment")]
float4 fragMain(VSOutput input) : SV_Target
{
    return float4(input.skinned.xy, 0.0, 1.0);
}
)";




const char* kConstantModule = R"(struct VSOutput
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
    return float4(0.25, 0.5, 0.75, 1.0);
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

/// The module under test includes the shipped skinning header, so the temporary storage has to carry
/// it. Copying the file (rather than re-deriving it) is what keeps this test about the real one.
/// The palette image's bytes, unchanged: the same read the sampling tests rely on, taken from the
/// producer's output rather than from the picture.
std::vector<float> readImageFloats(const IImage& image, uint32_t width, uint32_t height)
{
    std::vector<float> values(static_cast<std::size_t>(width) * height * 4, 0.0f);
    const auto*        glImage = static_cast<const OpenGLImage*>(&image);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(glImage->glTarget(), glImage->glHandle());
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glGetTexImage(glImage->glTarget(), 0, GL_RGBA, GL_FLOAT, values.data());
    return values;
}

void copyEngineShader(const std::filesystem::path& commonDir, const char* name)
{
    const std::filesystem::path enginePath = std::filesystem::path("Engine/Shader/Slang/Common") / name;
    std::ifstream               source(enginePath, std::ios::binary);
    ASSERT_TRUE(source.good()) << enginePath.generic_string();
    std::ofstream target(commonDir / name, std::ios::binary | std::ios::trunc);
    ASSERT_TRUE(target.good()) << (commonDir / name).generic_string();
    target << source.rdbuf();
}

class GLSkinningTexelsTest : public ::testing::Test
{
  protected:
    void SetUp() override
    {
        ASSERT_TRUE(createGLWindow(_window, "GLSkinningTexelsTest"));

        std::error_code error;
        _root = std::filesystem::temp_directory_path(error) / "ya-gl-skinning-texels";
        ASSERT_FALSE(error) << error.message();
        std::filesystem::remove_all(_root, error);
        std::filesystem::create_directories(_root / "cache", error);
        std::filesystem::create_directories(_root / "Common", error);
        ASSERT_FALSE(error) << error.message();
        copyEngineShader(_root / "Common", "Skinning.slang");
        copyEngineShader(_root / "Common", "Helper.slang");
        copyEngineShader(_root / "Common", "Limits.slang");
        std::ofstream module(_root / "SkinnedTexels.slang", std::ios::binary | std::ios::trunc);
        ASSERT_TRUE(module.good());
        module << kSkinnedModule;
        module.close();
        for (const auto& [name, text] : std::initializer_list<std::pair<const char*, const char*>>{
                 {"Constant.slang", kConstantModule}}) {
            std::ofstream file(_root / name, std::ios::binary | std::ios::trunc);
            ASSERT_TRUE(file.good()) << name;
            file << text;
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

        _target = createImageResource(*_render, ImageResourceCreateInfo{
                                                    .label  = "GLSkinningTexelsTarget",
                                                    .width  = kSize,
                                                    .height = kSize,
                                                    .format = EFormat::R8G8B8A8_UNORM,
                                                    .usage  = static_cast<EImageUsage::T>(EImageUsage::ColorAttachment | EImageUsage::TransferSrc),
                                                });
        ASSERT_NE(_target, nullptr);
        ASSERT_TRUE(_target->isValid());

        _dsl = IDescriptorSetLayout::create(_render.get(), DescriptorSetLayoutDesc{
                                                                .label    = "GLSkinningTexels_DSL",
                                                                .bindings = {{.binding        = 0,
                                                                              .descriptorType = EPipelineDescriptorType::CombinedImageSampler,
                                                                              .descriptorCount = 1,
                                                                              .stageFlags     = EShaderStage::Vertex}},
                                                            });
        ASSERT_NE(_dsl, nullptr);
        _pool = IDescriptorPool::create(_render.get(), DescriptorPoolCreateInfo{
                                                           .label     = "GLSkinningTexels_Pool",
                                                           .maxSets   = 1,
                                                           .poolSizes = {{.type = EPipelineDescriptorType::CombinedImageSampler, .descriptorCount = 1}},
                                                       });
        ASSERT_NE(_pool, nullptr);
        _set = _pool->allocateDescriptorSets(_dsl);
        ASSERT_TRUE(static_cast<bool>(_set));
        _layout = IPipelineLayout::create(_render.get(), "GLSkinningTexels_Layout", {}, {_dsl});
        ASSERT_NE(_layout, nullptr);
    }

    void TearDown() override
    {
        // The cache and the fixture both hold the palettes' GPU objects: both references have to go
        // before the context does, or their destructors release GL names with no context current.
        _cache.clear();
        _texels = {};
        _set = {};
        _pool.reset();
        _dsl.reset();
        _layout.reset();
        _target.reset();
        if (_render != nullptr) {
            _render->destroy();
            _render.reset();
        }
        _window.destroy();
        std::error_code error;
        std::filesystem::remove_all(_root, error);
    }

    /// The palettes through the production producer: packing, capacity and upload are its job, not
    /// the test's. The matrix is a shear so that its transpose lands elsewhere.
    void uploadPalette()
    {
        RenderSkinningPalette palette;
        palette.boneMatrices[0] = glm::mat4(glm::vec4(1.0f, 0.0f, 0.0f, 0.0f),
                                            glm::vec4(2.0f, 1.0f, 0.0f, 0.0f),
                                            glm::vec4(0.0f, 0.0f, 1.0f, 0.0f),
                                            glm::vec4(0.0f, 0.0f, 0.0f, 1.0f));
        ASSERT_NE(_render->getResourceFactory(), nullptr);
        _texels = _cache.resolveTexels(&_scene,
                                       /*sceneRevision=*/1,
                                       &palette,
                                       /*paletteCount=*/1,
                                       /*flightSlot=*/0,
                                       *_render->getResourceFactory(),
                                       *_render,
                                       "GLSkinningTexels");
        ASSERT_TRUE(_texels.isValid());
        _render->getDescriptorHelper()->updateDescriptorSets(
            {IDescriptorSetHelper::writeOneImage(_set, 0, _texels.image->getImageView(), _texels.sampler.get())},
            {});
    }

    std::shared_ptr<GLGraphicsPipeline> createPipeline(const std::string& module, const std::vector<std::string>& defines)
    {
        GraphicsPipelineCreateInfo ci{};
        ci.primitiveType               = EPrimitiveType::TriangleList;
        ci.rasterizationState.cullMode = ECullMode::None;
        ci.shaderDesc.shaderName       = module;
        ci.shaderDesc.defines          = defines;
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

    std::filesystem::path          _root;
    SDLNativeWindow                _window;
    std::unique_ptr<IRender>       _render;
    std::shared_ptr<ShaderStorage> _storage;
    std::shared_ptr<ImageResource> _target;
    SceneSkinningCache             _cache;
    SceneSkinningTexels            _texels;
    Scene                          _scene{"GLSkinningTexelsScene"};
    std::shared_ptr<IDescriptorSetLayout> _dsl;
    std::shared_ptr<IDescriptorPool>       _pool;
    DescriptorSetHandle                    _set{};
    std::shared_ptr<IPipelineLayout>       _layout;
};

} // namespace
TEST_F(GLSkinningTexelsTest, ReadsThePaletteAsTexelsAndAppliesTheMatrix)
{
    // Phase 1: the harness draws. A constant-colour program whose result is known says the frame
    // reaching the readback is the one this test recorded, before any palette is involved.
    {
        std::shared_ptr<GLGraphicsPipeline> constant = createPipeline("Constant.slang", {});
        ASSERT_NE(constant, nullptr);
        const std::vector<unsigned char> pixels = drawFrame(*constant);
        ASSERT_EQ(pixels.size(), static_cast<std::size_t>(kSize) * kSize * 4);
        const std::array<int, 4> centre = pixelAt(pixels, kSize / 2, kSize / 2);
        EXPECT_NEAR(centre[0], 64, 2);
        EXPECT_NEAR(centre[1], 128, 2);
        EXPECT_NEAR(centre[2], 191, 2);
    }

    // Phase 2: the palette the production producer packs is the palette in the image. Read back as
    // floats, so a half-precision or row-major packing cannot pass this.
    uploadPalette();
    _render->waitIdle();
    {
        // The whole level, not one row: glGetTexImage writes every row of the image, whatever the
        // caller thinks it holds.
        const uint32_t height = _texels.image->getHeight();
        ASSERT_GE(height, 1u);
        const std::vector<float> values = readImageFloats(*_texels.image->getImage(), kSkinningTexelWidth, height);
        ASSERT_EQ(values.size(), static_cast<std::size_t>(kSkinningTexelWidth) * height * 4);
        EXPECT_EQ(values[0], 1.0f) << "column 0 of the shear";
        EXPECT_EQ(values[1], 0.0f);
        EXPECT_EQ(values[4], 2.0f) << "column 1 of the shear";
        EXPECT_EQ(values[5], 1.0f);
    }

    // Phase 3: the same module the compatible tier builds reads those texels in the vertex stage and
    // lands where the matrix says. The tier forces YA_SKINNING_TEXTURE, and without it the palette
    // binding is a storage buffer, which this backend refuses.
    std::shared_ptr<GLGraphicsPipeline> pipeline = createPipeline("SkinnedTexels.slang", {"ENABLE_SKINNING 1", "SKINNING_SET_INDEX 0"});
    ASSERT_NE(pipeline, nullptr);

    const std::vector<unsigned char> pixels = drawFrame(*pipeline);
    ASSERT_EQ(pixels.size(), static_cast<std::size_t>(kSize) * kSize * 4);

    // The shear sends (1, 1, 0, 1) to (3, 1, 0, 1), scaled by 0.25 for the colour: 0.75 and 0.25.
    const std::array<int, 4> centre = pixelAt(pixels, kSize / 2, kSize / 2);
    EXPECT_NEAR(centre[0], 191, 2) << "the matrix's x";
    EXPECT_NEAR(centre[1], 64, 2) << "the matrix's y";
    // The transpose would be (1, 3): a read that transposed the texels lands here instead.
    EXPECT_GT(std::abs(centre[0] - 64), 32) << "x is not the transposed result";
    EXPECT_GT(std::abs(centre[1] - 191), 32) << "y is not the transposed result";
}

#endif

} // namespace ya
