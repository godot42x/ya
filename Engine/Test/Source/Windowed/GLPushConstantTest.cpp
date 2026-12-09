#include "RHI/Core/CommandBuffer.h"
#include "RHI/Core/Pipeline.h"
#include "RHI/Core/RenderPass.h"
#include "RHI/NativeWindow.h"
#include "RHI/Render.h"
#include "RHI/Shader.h"
#include "RHI/ShaderSlang/Processor.h"

#include <gtest/gtest.h>

#include <array>
#include <memory>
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

/// The engine module this suite draws: a triangle whose color and placement are push-constant
/// members. Its block is what the translator emits as pc.<member>.
const char* kShaderName = "Test/PushTriangle.slang";

/// The block as the shader lays it out: float4 tint, float2 shift, float scale (28 bytes).
struct PushValues
{
    float tint[4];
    float shift[2];
    float scale;
};

constexpr uint32_t kTintBytes = sizeof(float) * 4;
constexpr uint32_t kShiftOffset = kTintBytes;
constexpr uint32_t kShiftBytes = sizeof(float) * 2;
constexpr uint32_t kScaleOffset = kShiftOffset + kShiftBytes;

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

std::array<int, 4> pixelAt(const std::vector<unsigned char>& pixels, uint32_t x, uint32_t y)
{
    const std::size_t at = (static_cast<std::size_t>(y) * kSize + x) * 4;
    return std::array<int, 4>{pixels[at], pixels[at + 1], pixels[at + 2], pixels[at + 3]};
}

} // namespace

/// GL has no push-constant stage, so a layout's ranges are carried by the program's uniforms. What
/// this suite checks is the whole seam: the translator's member table names the uniforms, the sink
/// writes them per member, and a call that names one range leaves the others alone. A single draw
/// would pass even if every range overwrote the whole block, so the assertions are two frames that
/// must differ and one member that must survive a call it is not part of.
class GLPushConstantTest : public ::testing::Test
{
  protected:
    void SetUp() override
    {
        ASSERT_TRUE(createGLWindow(_window, "GLPushConstantTest"));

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

        _gl = dynamic_cast<GLRender*>(_render.get());
        ASSERT_NE(_gl, nullptr);

        const std::shared_ptr<IPipelineLayout> layout = IPipelineLayout::create(
            _render.get(), "GLPushConstantLayout",
            {PushConstantRange{.offset = 0, .size = sizeof(PushValues)}}, {});
        ASSERT_NE(layout, nullptr) << "a GL layout has to carry the ranges the recorder fills";
        _layout = layout;

        GraphicsPipelineCreateInfo pipelineCI{};
        pipelineCI.primitiveType               = EPrimitiveType::TriangleList;
        pipelineCI.rasterizationState.cullMode = ECullMode::None;
        pipelineCI.shaderDesc.shaderName       = kShaderName;
        pipelineCI.pipelineLayout              = _layout.get();

        gl::FProgramFailure                 failure;
        std::shared_ptr<GLGraphicsPipeline> pipeline = GLGraphicsPipeline::createFromDesc(_render.get(), pipelineCI, &failure);
        ASSERT_NE(pipeline, nullptr) << "GL program '" << failure.label << "': " << gl::programFailureName(failure.code)
                                     << " -- " << failure.detail;
        _pipeline = std::move(pipeline);

        IRenderResourceFactory* factory = _render->getResourceFactory();
        ASSERT_NE(factory, nullptr);
        _image = factory->createImage(ImageCreateInfo{
            .label       = "GLPushConstantTarget",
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

    /// One recorded frame: bind the program, write exactly [offset, offset + size) of \p values,
    /// draw the module's three vertices and read the target back. The window is the whole target,
    /// so the frame says what the uniform values did to the pixels, not merely that they arrived.
    std::vector<unsigned char> drawWith(const PushValues& values, uint32_t offset, uint32_t size)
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
            .clearValue = ClearValue(0.1f, 0.2f, 0.3f, 1.0f),
        });
        command.beginRendering(rendering);
        command.setViewport(0.0f, 0.0f, static_cast<float>(kSize), static_cast<float>(kSize), 0.0f, 1.0f);
        command.bindPipeline(_pipeline.get());
        command.pushConstants(_layout.get(), EShaderStage::All, offset, size,
                              reinterpret_cast<const uint8_t*>(&values) + offset);
        command.draw(3, 1, 0, 0);
        command.endRendering(rendering);
        if (!command.end()) {
            return {};
        }
        _render->waitIdle();
        return readTextureRGBA(*_image, kSize);
    }

    /// The uniform as the device holds it, read back by name: the only way to see a member that the
    /// frame cannot show (a member no visible geometry depends on still has to keep its value).
    std::array<float, 4> readUniform(const char* name)
    {
        std::array<float, 4> value{};
        const GLint          location = glGetUniformLocation(_pipeline->program(), name);
        EXPECT_GE(location, 0) << name << " is not a uniform of the linked program";
        if (location >= 0) {
            glGetUniformfv(_pipeline->program(), location, value.data());
        }
        return value;
    }

    SDLNativeWindow                   _window;
    std::unique_ptr<IRender>          _render;
    GLRender*                         _gl = nullptr;
    std::shared_ptr<IPipelineLayout>  _layout;
    std::shared_ptr<GLGraphicsPipeline> _pipeline;
    std::shared_ptr<IImage>           _image;
    std::shared_ptr<IImageView>       _view;
};

/// Acceptance: the member table names the program's uniforms, and the two draws differ.
TEST_F(GLPushConstantTest, TwoDrawsWithDifferentValuesDrawDifferently)
{
    ASSERT_EQ(_gl->glslDialect(), gl::EGlslDialect::Desktop) << "this test describes a desktop core context";

    const auto& members = _pipeline->pushMembers();
    ASSERT_EQ(members.size(), 3u) << "the module declares three members";
    EXPECT_EQ(members[0].member.name, "tint");
    EXPECT_EQ(members[0].member.uniform, "pc.tint");
    EXPECT_EQ(members[0].member.offset, 0u);
    EXPECT_EQ(members[0].member.bytes, 16u);
    EXPECT_EQ(members[1].member.name, "shift");
    EXPECT_EQ(members[1].member.offset, kShiftOffset);
    EXPECT_EQ(members[2].member.name, "scale");
    EXPECT_EQ(members[2].member.offset, kScaleOffset);
    for (const GLPushMember& member : members) {
        EXPECT_GE(member.location, 0) << member.member.uniform << " did not resolve";
    }

    PushValues red{};
    red.tint[0]  = 1.0f;
    red.tint[3]  = 1.0f;
    red.scale    = 1.0f;
    const std::vector<unsigned char> redFrame = drawWith(red, 0, sizeof(PushValues));
    ASSERT_EQ(redFrame.size(), static_cast<std::size_t>(kSize) * kSize * 4);

    // The second draw writes only the tint of the SAME pipeline: a range that named more would be
    // the silent substitution this backend refuses, and the frame below would still be red.
    PushValues blue{};
    blue.tint[2] = 1.0f;
    blue.tint[3] = 1.0f;
    const std::vector<unsigned char> blueFrame = drawWith(blue, 0, kTintBytes);
    ASSERT_EQ(blueFrame.size(), static_cast<std::size_t>(kSize) * kSize * 4);

    const std::array<int, 4> redCenter  = pixelAt(redFrame, kSize / 2, kSize / 2);
    const std::array<int, 4> blueCenter = pixelAt(blueFrame, kSize / 2, kSize / 2);
    EXPECT_GT(redCenter[0], 200) << "the first draw paints pc.tint red";
    EXPECT_LT(redCenter[2], 40);
    EXPECT_GT(blueCenter[2], 200) << "the second draw paints the same pipeline blue";
    EXPECT_LT(blueCenter[0], 40);
    EXPECT_NE(redCenter, blueCenter);
}

/// Acceptance: a call that names one range changes exactly that member. The frame proves the tint
/// survived (the shifted triangle is still red) and the uniform read-back proves the value the last
/// draw left in it was never overwritten.
TEST_F(GLPushConstantTest, APartialRangeLeavesTheOtherMembersAlone)
{
    PushValues values{};
    values.tint[0] = 1.0f;
    values.tint[3] = 1.0f;
    values.scale   = 1.0f;
    const std::vector<unsigned char> before = drawWith(values, 0, sizeof(PushValues));
    ASSERT_EQ(before.size(), static_cast<std::size_t>(kSize) * kSize * 4);
    EXPECT_GT(pixelAt(before, kSize / 2, kSize / 2)[0], 200);

    // Only the shift member: 0.6 in clip space moves the triangle clear of the centre pixel.
    PushValues shifted{};
    shifted.shift[0] = 0.6f;
    const std::vector<unsigned char> after = drawWith(shifted, kShiftOffset, kShiftBytes);
    ASSERT_EQ(after.size(), static_cast<std::size_t>(kSize) * kSize * 4);

    const std::array<int, 4> center = pixelAt(after, kSize / 2, kSize / 2);
    EXPECT_NEAR(center[0], 26, 4) << "the centre is the clear colour once the triangle has moved";
    EXPECT_NEAR(center[1], 51, 4);
    EXPECT_NEAR(center[2], 77, 4);

    const std::array<int, 4> moved = pixelAt(after, 220, kSize / 2);
    EXPECT_GT(moved[0], 200) << "the triangle is still red: the tint member was not part of the call";
    EXPECT_LT(moved[2], 40);

    const std::array<float, 4> tint = readUniform("pc.tint");
    EXPECT_FLOAT_EQ(tint[0], 1.0f) << "a call naming only shift must not touch tint";
    EXPECT_FLOAT_EQ(tint[1], 0.0f);
    EXPECT_FLOAT_EQ(tint[2], 0.0f);
    EXPECT_FLOAT_EQ(tint[3], 1.0f);

    const std::array<float, 4> shift = readUniform("pc.shift");
    EXPECT_FLOAT_EQ(shift[0], 0.6f);
    const std::array<float, 4> scale = readUniform("pc.scale");
    EXPECT_FLOAT_EQ(scale[0], 1.0f) << "scale kept the value the first call gave it";
}

#endif // YA_HAVE_GL_BACKEND

} // namespace ya
