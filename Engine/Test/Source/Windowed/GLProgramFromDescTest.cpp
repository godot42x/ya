
/// The same shape the real DebugRender has: the vertex stage's interface at location 0 is a float3
/// and the geometry stage's is a float4, so the outer two stages do not describe one another.
const char* kGeometryShader = R"(
struct VSOut
{
    float4 position : SV_Position;
    [[vk::location(0)]] float3 worldPos : WORLD_POS;
};

struct GSOut
{
    float4 position : SV_Position;
    [[vk::location(0)]] float4 color : COLOR;
};

[shader("vertex")]
VSOut vertMain(uint vertexId : SV_VertexID)
{
    VSOut output;
    output.position = float4(float(vertexId) - 1.0, float(vertexId) - 1.0, 0.0, 1.0);
    output.worldPos = float3(0.0, 0.0, 0.0);
    return output;
}

[shader("geometry")]
[maxvertexcount(3)]
void geomMain(triangle VSOut input[3], inout TriangleStream<GSOut> stream)
{
    for (uint index = 0; index < 3; ++index)
    {
        GSOut output;
        output.position = input[index].position;
        output.color    = float4(input[index].worldPos, 1.0);
        stream.Append(output);
    }
    stream.RestartStrip();
}

[shader("fragment")]
float4 fragMain(GSOut input) : SV_Target
{
    return input.color;
}
)";

#include "RHI/Core/CommandBuffer.h"
#include "RHI/Core/Pipeline.h"
#include "RHI/Core/RenderPass.h"
#include "RHI/NativeWindow.h"
#include "RHI/Render.h"
#include "RHI/Shader.h"
#include "RHI/ShaderSlang/Processor.h"

#include <gtest/gtest.h>

#include <array>
#include <filesystem>
#include <fstream>
#include <memory>
#include <set>
#include <string>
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

constexpr uint32_t kSize = 256;

/// The engine's own Slang module, compiled to SPIR-V and translated to GLSL at run time. Its
/// subject is the triangle the present suite already asserts on, so the pixel expectations below
/// are that known-good frame's, not numbers invented here.
const char* kShaderName = "Test/RhiTriangle.slang";

/// The label a program or a refusal reports is the description's cache key -- and the description this
/// device builds is not the bare one: a compatible tier appends its skinning axis to every module
/// (see GLGraphicsPipeline::effectiveShaderDesc), so the key carries it too.
std::string deviceLabel(std::string_view shaderName, std::vector<std::string> defines = {})
{
    ShaderDesc desc;
    desc.shaderName = std::string(shaderName);
    desc.defines    = std::move(defines);
    desc.defines.push_back("YA_SKINNING_TEXTURE 1");
    desc.defines.push_back("YA_GL 2");
    return desc.cacheKey();
}

/// A module the compatible-pipeline target cannot express: it only reads an SSBO, which the GL
/// compatible target (UBO only) has no way to bind.
/// Two combined samplers in one program: the shape whose units `glUniform1iv` has to write.
const char* kTwoSamplerShader = R"(
struct VSOutput
{
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

[[vk::binding(0, 0)]] Texture2D<float4> uTextureA;
[[vk::binding(0, 0)]] SamplerState uSamplerA;
[[vk::binding(1, 0)]] Texture2D<float4> uTextureB;
[[vk::binding(1, 0)]] SamplerState uSamplerB;

[shader("vertex")]
VSOutput vertMain(uint vertexId : SV_VertexID)
{
    float2 uv = float2((vertexId << 1) & 2, vertexId & 2);
    VSOutput output;
    output.position = float4(uv * 2.0 - 1.0, 0.0, 1.0);
    output.uv       = uv;
    return output;
}

[shader("fragment")]
float4 fragMain(VSOutput input) : SV_Target
{
    return float4(uTextureA.Sample(uSamplerA, input.uv).rgb + uTextureB.Sample(uSamplerB, input.uv).rgb, 1.0);
}
)";
const char* kStorageBufferShader = R"(
RWStructuredBuffer<float> outBuffer;

struct VSOutput
{
    float4 position : SV_Position;
};

[shader("vertex")]
VSOutput vertMain(uint vertexId : SV_VertexID)
{
    VSOutput output;
    output.position = float4(0.0, 0.0, 0.0, 1.0);
    return output;
}

[shader("fragment")]
float4 fragMain(VSOutput input) : SV_Target
{
    return float4(outBuffer[0], 0.0, 0.0, 1.0);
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

} // namespace

/// The first slice of the runtime producer: a ShaderDesc becomes GLSL here, at run time, and what
/// it draws is checked against a frame whose numbers predate it.
///
/// The device step exists already (a hand-written GLSL pair proves record -> flush -> replay ->
/// rasterize -> read back). What this suite adds is the step that was missing: the engine's Slang
/// module goes through the translator, and the pixels say whether the translation kept the shader's
/// meaning rather than merely linking.
class GLProgramFromDescTest : public ::testing::Test
{
  protected:
    void SetUp() override
    {
        ASSERT_TRUE(createGLWindow(_window, "GLProgramFromDescTest"));

        RenderCreateInfo ci;
        ci.renderAPI = ERenderAPI::OpenGL;
        ci.startupSurfaces.push_back(StartupSurfaceDesc{
            .surface     = &_window,
            .swapchainCI = SwapchainCreateInfo{.bVsync = false},
        });
        _render.reset(IRender::create(ci));
        ASSERT_NE(_render, nullptr);
        // The backend consumes the shader service while it builds a program, so the service is
        // injected before init -- the same order the GUI host and the render runtime use.
        _render->setShaderStorage(makeStorage("Engine/Shader/Slang"));
        ASSERT_TRUE(_render->init(ci));
        ASSERT_TRUE(ya::test::loadGLEntryPoints());

        _gl = dynamic_cast<GLRender*>(_render.get());
        ASSERT_NE(_gl, nullptr);
    }

    void TearDown() override
    {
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

    /// Records the shader's three vertices into \p image through the RHI's command buffer and reads
    /// the target back. No vertex buffer: the module takes its corners from SV_VertexID, so the only
    /// inputs are the draw's own coordinates.
    std::vector<unsigned char> drawTriangle(IImage& image, IImageView& view, IGraphicsPipeline& pipeline)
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
            .image     = &image,
            .imageView = &view,
            .loadOp    = EAttachmentLoadOp::Clear,
            .storeOp   = EAttachmentStoreOp::Store,
            // k/255 makes the clear bytes independent of whether the driver truncates or rounds.
            .clearValue = ClearValue(26.0f / 255.0f, 51.0f / 255.0f, 77.0f / 255.0f, 1.0f),
        });
        command.beginRendering(rendering);
        command.setViewport(0.0f, 0.0f, static_cast<float>(kSize), static_cast<float>(kSize), 0.0f, 1.0f);
        command.bindPipeline(&pipeline);
        command.draw(3, 1, 0, 0);
        command.endRendering(rendering);
        if (!command.end()) {
            return {};
        }
        _render->waitIdle();
        return readTextureRGBA(image, kSize);
    }

    SDLNativeWindow             _window;
    std::unique_ptr<IRender>    _render;
    GLRender*                   _gl = nullptr;
    std::shared_ptr<IImage>     _image;
    std::shared_ptr<IImageView> _view;
};

/// Acceptance: the translated program rasterizes the frame the hand-written pair produces, pixel
/// for pixel, and the description's own identity travels with the program.
TEST_F(GLProgramFromDescTest, DrawsASlangModuleIntoTheKnownFrame)
{
    ASSERT_EQ(_gl->glslDialect(), gl::EGlslDialect::Desktop) << "this test describes a desktop core context";

    IRenderResourceFactory* factory = _render->getResourceFactory();
    ASSERT_NE(factory, nullptr);
    _image = factory->createImage(ImageCreateInfo{
        .label       = "GLProgramFromDescTarget",
        .format      = EFormat::R8G8B8A8_UNORM,
        .extent      = {.width = kSize, .height = kSize, .depth = 1},
        .mipLevels   = 1,
        .arrayLayers = 1,
        .usage       = static_cast<EImageUsage::T>(EImageUsage::ColorAttachment | EImageUsage::Sampled),
    });
    ASSERT_NE(_image, nullptr);
    _view = factory->createImageView(_image, ImageViewCreateInfo{});
    ASSERT_NE(_view, nullptr);

    GraphicsPipelineCreateInfo ci{};
    ci.primitiveType               = EPrimitiveType::TriangleList;
    ci.rasterizationState.cullMode = ECullMode::None;
    ci.shaderDesc.shaderName       = kShaderName;

    gl::FProgramFailure                 failure;
    std::shared_ptr<GLGraphicsPipeline> pipeline = GLGraphicsPipeline::createFromDesc(_render.get(), ci, &failure);
    ASSERT_NE(pipeline, nullptr) << "GL program '" << failure.label << "': " << gl::programFailureName(failure.code)
                                 << " -- " << failure.detail;
    EXPECT_EQ(failure.code, gl::EProgramFailure::None);
    EXPECT_EQ(pipeline->getName(), deviceLabel(kShaderName))
        << "the program is named after the description's cache key";
    EXPECT_NE(pipeline->getHandle(), nullptr) << "a pipeline that exists must have a program";

    // The key names the module, the dialect and the translator, so a cache can tell two programs
    // apart without asking the device again.
    EXPECT_EQ(pipeline->programKey().rfind(kShaderName, 0), 0u) << pipeline->programKey();
    EXPECT_NE(pipeline->programKey().find(std::string("desktop:") + std::to_string(_gl->glslVersion())), std::string::npos)
        << pipeline->programKey();
    EXPECT_NE(pipeline->programKey().find("translator:"), std::string::npos) << pipeline->programKey();

    const std::vector<unsigned char> pixels = drawTriangle(*_image, *_view, *pipeline);
    ASSERT_EQ(pixels.size(), static_cast<std::size_t>(kSize) * kSize * 4);

    const auto pixelAt = [&pixels](uint32_t x, uint32_t y)
    {
        const std::size_t at = (static_cast<std::size_t>(y) * kSize + x) * 4;
        return std::array<int, 4>{pixels[at], pixels[at + 1], pixels[at + 2], pixels[at + 3]};
    };

    EXPECT_EQ(pixelAt(0, 0), (std::array<int, 4>{26, 51, 77, 255})) << "the clear survives outside the triangle";
    EXPECT_EQ(pixelAt(kSize / 2, kSize / 2), (std::array<int, 4>{255, 64, 0, 255}))
        << "the fragment stage's constant colour, in this context's rounding";

    std::set<std::array<int, 3>> distinct;
    std::size_t                  trianglePixels = 0;
    for (uint32_t y = 0; y < kSize; ++y) {
        for (uint32_t x = 0; x < kSize; ++x) {
            const std::array<int, 4> texel = pixelAt(x, y);
            distinct.insert(std::array<int, 3>{texel[0], texel[1], texel[2]});
            if (texel[0] == 255 && texel[1] == 64 && texel[2] == 0) {
                ++trianglePixels;
            }
        }
    }
    EXPECT_EQ(distinct.size(), 2u) << "one clear colour and one shaded colour, nothing in between";
    const double coverage = static_cast<double>(trianglePixels) / (static_cast<double>(kSize) * kSize);
    EXPECT_NEAR(coverage, 0.3175, 0.0005) << "the triangle's area as the present suite already measures it";
}

/// The same description translated twice is one program identity: a cache can key on it. A different
/// define set is a different identity, because the module it materialises is different.
TEST_F(GLProgramFromDescTest, KeysTheProgramByItsModuleAndTheDevice)
{
    GraphicsPipelineCreateInfo ci{};
    ci.primitiveType         = EPrimitiveType::TriangleList;
    ci.shaderDesc.shaderName = kShaderName;

    gl::FProgramFailure                 first;
    gl::FProgramFailure                 second;
    std::shared_ptr<GLGraphicsPipeline> a = GLGraphicsPipeline::createFromDesc(_render.get(), ci, &first);
    std::shared_ptr<GLGraphicsPipeline> b = GLGraphicsPipeline::createFromDesc(_render.get(), ci, &second);
    ASSERT_NE(a, nullptr) << first.detail;
    ASSERT_NE(b, nullptr) << second.detail;
    EXPECT_EQ(a->programKey(), b->programKey());

    GraphicsPipelineCreateInfo tintedCI = ci;
    tintedCI.shaderDesc.defines         = {"YA_UNUSED_DEFINE"};
    gl::FProgramFailure                 third;
    std::shared_ptr<GLGraphicsPipeline> tinted = GLGraphicsPipeline::createFromDesc(_render.get(), tintedCI, &third);
    ASSERT_NE(tinted, nullptr) << third.detail;
    EXPECT_NE(tinted->programKey(), a->programKey()) << "the defines are part of the module's identity";
}

/// A description that cannot become a program is refused by name, and no pipeline comes back:
/// the alternative -- a pipeline that exists and draws nothing -- is a frame with no explanation.
TEST_F(GLProgramFromDescTest, NamesWhyADescriptionCannotBecomeAProgram)
{
    GraphicsPipelineCreateInfo ci{};
    ci.shaderDesc.shaderName = "Test/NoSuchShader.slang";

    gl::FProgramFailure failure;
    EXPECT_EQ(GLGraphicsPipeline::createFromDesc(_render.get(), ci, &failure), nullptr);
    EXPECT_EQ(failure.code, gl::EProgramFailure::CompileError);
    EXPECT_EQ(failure.label, deviceLabel("Test/NoSuchShader.slang")) << "the label is the description's cache key";
    EXPECT_FALSE(failure.detail.empty()) << "the log line carries this reason next to the label";
}

/// A capability the target rules out is refused before anything is compiled for it, with the code
/// that says "this shader will never run here" rather than "this shader failed to build".
TEST_F(GLProgramFromDescTest, RefusesAModuleTheTargetCannotExpress)
{
    const std::filesystem::path root = std::filesystem::path("Engine/Intermediate/Shader/GLProgramFromDescTest");
    std::filesystem::create_directories(root);
    {
        std::ofstream shader(root / "StorageBuffer.slang", std::ios::binary | std::ios::trunc);
        ASSERT_TRUE(shader.good());
        shader << kStorageBufferShader;
    }
    // A deliberately unbuildable module lives in the generated tree, not in the shader source tree,
    // where the codegen would try to compile it on every build.
    _render->setShaderStorage(makeStorage(root.generic_string()));

    GraphicsPipelineCreateInfo ci{};
    ci.shaderDesc.shaderName = "StorageBuffer.slang";

    gl::FProgramFailure failure;
    EXPECT_EQ(GLGraphicsPipeline::createFromDesc(_render.get(), ci, &failure), nullptr);
    EXPECT_EQ(failure.code, gl::EProgramFailure::RefusedCapability);
    EXPECT_EQ(failure.label, deviceLabel("StorageBuffer.slang"));
    EXPECT_NE(failure.detail.find("no SSBO"), std::string::npos) << failure.detail;
}

/// The layout names no symbol and the module does: the block is pointed at by the name the shader's
/// own reflection reports. A layout that had to repeat the name would be a second place for the two
/// to disagree, and the copy that drifts is always the hand-written one.
///
/// The module is the one the deferred runtime actually failed on: `EntityId.slang` declares
/// `[[vk::binding(0, 0)]] ConstantBuffer<FrameData> uFrame` and the pass's layout used to leave the
/// name empty, so GL refused the program and the whole 3D pipeline stopped here.
TEST_F(GLProgramFromDescTest, ABindingTheModuleNamesNeedsNoNameInItsLayout)
{
    const std::shared_ptr<IDescriptorSetLayout> frame = IDescriptorSetLayout::create(
        _render.get(),
        DescriptorSetLayoutDesc{
            .label    = "EntityIdLike_Frame",
            .bindings = {{.binding = 0, .descriptorType = EPipelineDescriptorType::UniformBuffer, .stageFlags = EShaderStage::Vertex}},
        });
    ASSERT_NE(frame, nullptr);
    const std::shared_ptr<IPipelineLayout> layout = IPipelineLayout::create(
        _render.get(),
        "EntityIdLike_Layout",
        {PushConstantRange{.offset = 0, .size = 128, .stageFlags = EShaderStage::Vertex | EShaderStage::Fragment}},
        {frame});
    ASSERT_NE(layout, nullptr);

    GraphicsPipelineCreateInfo ci{};
    ci.primitiveType               = EPrimitiveType::TriangleList;
    ci.rasterizationState.cullMode = ECullMode::None;
    ci.shaderDesc.shaderName       = "EntityId.slang";
    ci.pipelineLayout              = layout.get();

    gl::FProgramFailure                 failure;
    std::shared_ptr<GLGraphicsPipeline> pipeline = GLGraphicsPipeline::createFromDesc(_render.get(), ci, &failure);
    ASSERT_NE(pipeline, nullptr) << "GL program '" << failure.label << "': " << gl::programFailureName(failure.code)
                                << " -- " << failure.detail;
    EXPECT_FALSE(pipeline->programKey().empty());
}

/// A binding no stage of the module names has nothing to point at. Refused by name -- which set and
/// which binding -- so the pass author reads the one fact they need instead of a program that links
/// with the block left on whatever binding the ranking happened to give it.
/// A layout is a superset of what any one program reads: a set carries bindings that other passes,
/// other materials or other defines consume. A binding neither the declaration nor the module names
/// is therefore one THIS program does not use -- skipping it keeps a legal program legal, and the
/// frame proves nothing else changed.
TEST_F(GLProgramFromDescTest, ALayoutBindingTheProgramDoesNotUseIsSkipped)
{
    const std::shared_ptr<IDescriptorSetLayout> frame = IDescriptorSetLayout::create(
        _render.get(),
        DescriptorSetLayoutDesc{
            .label    = "Superset_Frame",
            .bindings = {{.binding = 0, .descriptorType = EPipelineDescriptorType::UniformBuffer, .stageFlags = EShaderStage::Vertex},
                         {.binding = 3, .descriptorType = EPipelineDescriptorType::CombinedImageSampler, .stageFlags = EShaderStage::Fragment}},
        });
    ASSERT_NE(frame, nullptr);
    const std::shared_ptr<IPipelineLayout> layout =
        IPipelineLayout::create(_render.get(), "Superset_Layout", {}, {frame});
    ASSERT_NE(layout, nullptr);

    GraphicsPipelineCreateInfo ci{};
    ci.primitiveType               = EPrimitiveType::TriangleList;
    ci.rasterizationState.cullMode = ECullMode::None;
    ci.shaderDesc.shaderName       = kShaderName;
    ci.pipelineLayout              = layout.get();

    gl::FProgramFailure                 failure;
    std::shared_ptr<GLGraphicsPipeline> pipeline = GLGraphicsPipeline::createFromDesc(_render.get(), ci, &failure);
    ASSERT_NE(pipeline, nullptr) << "GL program '" << failure.label << "': " << gl::programFailureName(failure.code)
                                << " -- " << failure.detail;
    EXPECT_FALSE(pipeline->programKey().empty());

    IRenderResourceFactory* factory = _render->getResourceFactory();
    ASSERT_NE(factory, nullptr);
    _image = factory->createImage(ImageCreateInfo{
        .label       = "GLProgramFromDescSupersetTarget",
        .format      = EFormat::R8G8B8A8_UNORM,
        .extent      = {.width = kSize, .height = kSize, .depth = 1},
        .mipLevels   = 1,
        .arrayLayers = 1,
        .usage       = static_cast<EImageUsage::T>(EImageUsage::ColorAttachment | EImageUsage::Sampled),
    });
    ASSERT_NE(_image, nullptr);
    _view = factory->createImageView(_image, ImageViewCreateInfo{});
    ASSERT_NE(_view, nullptr);

    const std::vector<unsigned char> pixels = drawTriangle(*_image, *_view, *pipeline);
    ASSERT_EQ(pixels.size(), static_cast<std::size_t>(kSize) * kSize * 4);
    const std::size_t centre = (static_cast<std::size_t>(kSize / 2) * kSize + kSize / 2) * 4;
    EXPECT_EQ((std::array<int, 4>{pixels[centre], pixels[centre + 1], pixels[centre + 2], pixels[centre + 3]}),
              (std::array<int, 4>{255, 64, 0, 255}))
        << "the same frame the module draws without that layout";
}

/// The other direction: a name the declaration states and the program does not have is a real
/// mistake -- the pass asked for a symbol that is not there -- and it is refused by that name.
TEST_F(GLProgramFromDescTest, ANameTheProgramDoesNotDeclareIsRefused)
{
    const std::shared_ptr<IDescriptorSetLayout> frame = IDescriptorSetLayout::create(
        _render.get(),
        DescriptorSetLayoutDesc{
            .label    = "WrongName_Frame",
            .bindings = {{.binding  = 0,
                          .descriptorType = EPipelineDescriptorType::UniformBuffer,
                          .stageFlags = EShaderStage::Vertex,
                          .name       = "NotInTheProgram"}},
        });
    ASSERT_NE(frame, nullptr);
    const std::shared_ptr<IPipelineLayout> layout =
        IPipelineLayout::create(_render.get(), "WrongName_Layout", {}, {frame});
    ASSERT_NE(layout, nullptr);

    GraphicsPipelineCreateInfo ci{};
    ci.primitiveType               = EPrimitiveType::TriangleList;
    ci.rasterizationState.cullMode = ECullMode::None;
    ci.shaderDesc.shaderName       = kShaderName;
    ci.pipelineLayout              = layout.get();

    gl::FProgramFailure failure;
    EXPECT_EQ(GLGraphicsPipeline::createFromDesc(_render.get(), ci, &failure), nullptr);
    EXPECT_EQ(failure.code, gl::EProgramFailure::RefusedCapability) << failure.detail;
    EXPECT_NE(failure.detail.find("NotInTheProgram"), std::string::npos) << failure.detail;
}

/// glUniform* writes into the program that is current. The sampler units are written during pipeline
/// creation, when this program is not: the call raises GL_INVALID_OPERATION and every sampler keeps
/// its default unit, so a program that declares two textures reads one of them twice -- and the error
/// surfaces later, against whatever call next looks at the queue (an image creation, in the runtime).
/// The units live in the linked program, so they are read back from it; the queue is asserted too,
/// because a pipeline that builds by raising an error hands that error to the next call.
TEST_F(GLProgramFromDescTest, PointsEverySamplerAtItsOwnUnit)
{
    const std::filesystem::path root = std::filesystem::path("Engine/Intermediate/Shader/GLProgramFromDescTest");
    std::filesystem::create_directories(root);
    {
        std::ofstream shader(root / "TwoSamplers.slang", std::ios::binary | std::ios::trunc);
        ASSERT_TRUE(shader.good());
        shader << kTwoSamplerShader;
    }
    _render->setShaderStorage(makeStorage(root.generic_string()));

    const std::shared_ptr<IDescriptorSetLayout> textures = IDescriptorSetLayout::create(
        _render.get(),
        DescriptorSetLayoutDesc{
            .label    = "TwoSamplers_Textures",
            .bindings = {{.binding = 0, .descriptorType = EPipelineDescriptorType::CombinedImageSampler, .stageFlags = EShaderStage::Fragment},
                         {.binding = 1, .descriptorType = EPipelineDescriptorType::CombinedImageSampler, .stageFlags = EShaderStage::Fragment}},
        });
    ASSERT_NE(textures, nullptr);
    const std::shared_ptr<IPipelineLayout> layout =
        IPipelineLayout::create(_render.get(), "TwoSamplers_Layout", {}, {textures});
    ASSERT_NE(layout, nullptr);

    GraphicsPipelineCreateInfo ci{};
    ci.primitiveType               = EPrimitiveType::TriangleList;
    ci.rasterizationState.cullMode = ECullMode::None;
    ci.shaderDesc.shaderName       = "TwoSamplers.slang";
    ci.pipelineLayout              = layout.get();

    gl::FProgramFailure                 failure;
    std::shared_ptr<GLGraphicsPipeline> pipeline = GLGraphicsPipeline::createFromDesc(_render.get(), ci, &failure);
    ASSERT_NE(pipeline, nullptr) << "GL program '" << failure.label << "': " << gl::programFailureName(failure.code)
                                << " -- " << failure.detail;

    EXPECT_EQ(static_cast<int>(glGetError()), static_cast<int>(GL_NO_ERROR))
        << "pipeline creation left a GL error pending for the next call to inherit";

    const GLuint program = pipeline->program();
    ASSERT_NE(program, 0u);
    glUseProgram(program);
    GLint uniformCount = 0;
    glGetProgramiv(program, GL_ACTIVE_UNIFORMS, &uniformCount);
    std::vector<GLint> units;
    for (GLint uniform = 0; uniform < uniformCount; ++uniform) {
        GLchar name[128] = {};
        GLenum type      = 0;
        GLint  size      = 0;
        glGetActiveUniform(program, static_cast<GLuint>(uniform), sizeof(name), nullptr, &size, &type, name);
        if (type != GL_SAMPLER_2D) {
            continue;
        }
        GLint unit = -1;
        glGetUniformiv(program, glGetUniformLocation(program, name), &unit);
        units.push_back(unit);
    }
    glUseProgram(0);
    while (glGetError() != GL_NO_ERROR) {
    }

    ASSERT_EQ(units.size(), 2u) << "both samplers have to be active for their units to be readable";
    std::ranges::sort(units);
    EXPECT_EQ(units[0], 0);
    EXPECT_EQ(units[1], 1) << "two samplers on one unit read the same texture";
}


/// A module with a geometry stage cannot be built by the compatible pipeline: it links a vertex and a
/// fragment stage only, and the stages in between are what make the two outer interfaces agree. The
/// refusal has to name the stage -- the alternative is a driver link error about ya_varying_l2,
/// which names a variable and nothing a pass author can act on.
TEST_F(GLProgramFromDescTest, RefusesAModuleWithAGeometryStageByName)
{
    const std::filesystem::path root = std::filesystem::path("Engine/Intermediate/Shader/GLProgramFromDescTest");
    std::filesystem::create_directories(root);
    {
        std::ofstream shader(root / "GeometryStage.slang", std::ios::binary | std::ios::trunc);
        ASSERT_TRUE(shader.good());
        shader << kGeometryShader;
    }
    _render->setShaderStorage(makeStorage(root.generic_string()));

    GraphicsPipelineCreateInfo ci{};
    ci.shaderDesc.shaderName = "GeometryStage.slang";

    gl::FProgramFailure failure;
    EXPECT_EQ(GLGraphicsPipeline::createFromDesc(_render.get(), ci, &failure), nullptr)
        << "a geometry stage is not something the compatible pipeline can link around";
    EXPECT_EQ(failure.code, gl::EProgramFailure::RefusedCapability);
    EXPECT_NE(failure.detail.find("Geometry stage"), std::string::npos) << failure.detail;
    EXPECT_EQ(failure.detail.find("ya_varying"), std::string::npos)
        << "the refusal is about the stage, not about a varying that has no single answer here";
}

#endif // YA_HAVE_GL_BACKEND

} // namespace ya
