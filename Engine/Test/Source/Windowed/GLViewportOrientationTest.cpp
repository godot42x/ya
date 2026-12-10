#include "RHI/Core/CommandBuffer.h"
#include "RHI/Core/Pipeline.h"
#include "RHI/Core/RenderingInfoUtils.h"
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

/// A fullscreen triangle that paints its own clip-space Y as grey. The value is the point:
/// the colour written at a pixel says which clip-space height landed on that storage row,
/// so the readback answers "where is the top of the picture" without any assumption about
/// the viewport the pass used.
const char* kShaderName = "ViewportOrientation.slang";

const char* kModule = R"(
struct VSOutput
{
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

[shader("vertex")]
VSOutput vertMain(uint vertexId : SV_VertexID)
{
    float2 corner = vertexId == 0 ? float2(-1.0, -1.0) : (vertexId == 1 ? float2(3.0, -1.0) : float2(-1.0, 3.0));
    VSOutput output;
    output.position = float4(corner, 0.0, 1.0);
    output.uv = corner * 0.5 + 0.5;
    return output;
}

[shader("fragment")]
float4 fragMain(VSOutput input) : SV_Target
{
    return float4(input.uv.y, input.uv.y, input.uv.y, 1.0);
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

/// glGetTexImage returns rows starting at the texture's row 0, which is what an RHI image
/// calls its first row. No flip here on purpose: the assertion is about storage order.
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

int redAt(const std::vector<unsigned char>& pixels, uint32_t x, uint32_t y)
{
    return pixels[(static_cast<std::size_t>(y) * kSize + x) * 4];
}

uint32_t nonBackgroundCount(const std::vector<unsigned char>& pixels)
{
    uint32_t count = 0;
    for (std::size_t i = 0; i < pixels.size(); i += 4) {
        if (pixels[i] > 8) {
            ++count;
        }
    }
    return count;
}

} // namespace

/// What a reversed viewport costs a pass that culls.
///
/// GL has no negative-height viewport, so the direction is emulated by flipping the vertex's
/// clip-space Y. That mirrors the winding, and a pass that keeps its declared front face will
/// then cull exactly the geometry it meant to draw. A finished frame usually hides it -- the
/// default scene has nothing to cull against -- so the assertion is made against a target read
/// back directly.
class GLViewportOrientationTest : public ::testing::Test
{
  protected:
    void SetUp() override
    {
        ASSERT_TRUE(createGLWindow(_window, "GLViewportOrientationTest"));

        _root = std::filesystem::temp_directory_path() / "ya-gl-viewport-orientation";
        std::error_code error;
        std::filesystem::remove_all(_root, error);
        std::filesystem::create_directories(_root / "cache", error);
        ASSERT_FALSE(error) << error.message();
        {
            std::ofstream module(_root / kShaderName, std::ios::binary | std::ios::trunc);
            ASSERT_TRUE(module.good());
            module << kModule;
        }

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

        _gl = dynamic_cast<GLRender*>(_render.get());
        ASSERT_NE(_gl, nullptr);

        _layout = IPipelineLayout::create(_render.get(), "GLViewportOrientationLayout", {}, {});
        ASSERT_NE(_layout, nullptr);

        IRenderResourceFactory* factory = _render->getResourceFactory();
        ASSERT_NE(factory, nullptr);
        _image = factory->createImage(ImageCreateInfo{
            .label       = "GLViewportOrientationTarget",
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

    std::shared_ptr<GLGraphicsPipeline> makePipeline(ECullMode::T cullMode, EFrontFaceType::T frontFace)
    {
        GraphicsPipelineCreateInfo pipelineCI{};
        pipelineCI.primitiveType                       = EPrimitiveType::TriangleList;
        pipelineCI.rasterizationState.cullMode         = cullMode;
        pipelineCI.rasterizationState.frontFace        = frontFace;
        pipelineCI.shaderDesc.shaderName               = kShaderName;
        pipelineCI.pipelineLayout                      = _layout.get();

        gl::FProgramFailure                 failure;
        std::shared_ptr<GLGraphicsPipeline> pipeline = GLGraphicsPipeline::createFromDesc(_render.get(), pipelineCI, &failure);
        EXPECT_NE(pipeline, nullptr) << "GL program '" << failure.label << "': " << gl::programFailureName(failure.code)
                                     << " -- " << failure.detail;
        return pipeline;
    }

    /// One recorded frame over the whole target. `bUseSceneCategory` asks for the viewport the
    /// renderer gives 3D scene content, so a case can assert the convention that content gets.
    std::vector<unsigned char> drawFrame(bool bReverseY, bool bUseSceneCategory = false, bool bClipTopHalf = false)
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
        if (bUseSceneCategory) {
            setSceneViewport(command, kSize, kSize);
        }
        else {
            viewport_detail::apply(command, kSize, kSize, bReverseY);
        }
        if (bClipTopHalf) {
            // RHI scissor coordinates start at the picture's top-left corner, like the images
            // this API describes.
            command.setScissor(0, 0, kSize, kSize / 2);
        }
        command.bindPipeline(_pipeline.get());
        command.draw(3, 1, 0, 0);
        command.endRendering(rendering);
        if (!command.end()) {
            return {};
        }
        _render->waitIdle();
        return readTextureRGBA(*_image, kSize);
    }

    SDLNativeWindow                     _window;
    std::unique_ptr<IRender>            _render;
    GLRender*                           _gl = nullptr;
    std::shared_ptr<ShaderStorage>      _storage;
    std::shared_ptr<IPipelineLayout>    _layout;
    std::shared_ptr<GLGraphicsPipeline> _pipeline;
    std::shared_ptr<IImage>             _image;
    std::shared_ptr<IImageView>         _view;
    std::filesystem::path               _root;
};

/// Acceptance: a reversed viewport mirrors the winding the rasteriser sees, so a pipeline that
/// culls back faces must keep its front face instead of culling the geometry it meant to draw.
/// Acceptance: a scene viewport leaves the top of the picture in storage row 0, so a screen-space
/// reader can turn a texel into a position with one expression on every backend.
TEST_F(GLViewportOrientationTest, SceneViewportStoresThePictureTopInRowZero)
{
    ASSERT_EQ(_gl->glslDialect(), gl::EGlslDialect::Desktop) << "this test describes a desktop core context";
    _pipeline = makePipeline(ECullMode::None, EFrontFaceType::CounterClockWise);
    ASSERT_NE(_pipeline, nullptr);

    const std::vector<unsigned char> pixels = drawFrame(/*bReverseY=*/false, /*bUseSceneCategory=*/true);
    ASSERT_EQ(pixels.size(), static_cast<std::size_t>(kSize) * kSize * 4);

    // Pixel centres sit half a pixel inside the edges, so the extremes are near 255/0 rather
    // than exactly them; the assertion is which end is which.
    EXPECT_GT(redAt(pixels, kSize / 2, 0), 250)
        << "storage row 0 must be the picture top (clip y = +1), got "
        << static_cast<int>(redAt(pixels, kSize / 2, 0));
    EXPECT_LT(redAt(pixels, kSize / 2, kSize - 1), 5)
        << "the last storage row must be the picture bottom (clip y = -1), got "
        << static_cast<int>(redAt(pixels, kSize / 2, kSize - 1));
}

TEST_F(GLViewportOrientationTest, ReversedViewportDoesNotCullFrontFacingGeometry)
{
    ASSERT_EQ(_gl->glslDialect(), gl::EGlslDialect::Desktop) << "this test describes a desktop core context";
    _pipeline = makePipeline(ECullMode::Back, EFrontFaceType::CounterClockWise);
    ASSERT_NE(_pipeline, nullptr);

    const uint32_t upright = nonBackgroundCount(drawFrame(/*bReverseY=*/false));
    const uint32_t reversed = nonBackgroundCount(drawFrame(/*bReverseY=*/true));

    EXPECT_GT(upright, kSize * kSize / 2) << "the unflipped draw is the control: its triangle must be visible";
    EXPECT_EQ(reversed, upright)
        << "a reversed viewport culled the same triangle the unflipped one kept: the sink is not "
           "compensating the front face for the clip-space Y flip";
}

/// Acceptance: a scissor rectangle is read in the RHI's top-left frame, and the row flip that
/// makes that true exists only for the viewports that need it.
///
/// Two cases, and the pair is the point: a reversed viewport already leaves the picture top in
/// GL's bottom row, so flipping the clip by the target height there lands it in the other half of
/// the target -- a screen-space HUD clipped to the top lost every fragment that way. The upright
/// case is the control: it still needs the flip, so removing it instead of conditioning it fails
/// here.
TEST_F(GLViewportOrientationTest, ScissorFollowsTheViewportDirection)
{
    ASSERT_EQ(_gl->glslDialect(), gl::EGlslDialect::Desktop) << "this test describes a desktop core context";
    _pipeline = makePipeline(ECullMode::None, EFrontFaceType::CounterClockWise);
    ASSERT_NE(_pipeline, nullptr);

    const auto brightHalves = [](const std::vector<unsigned char>& pixels) {
        std::pair<uint32_t, uint32_t> halves{0, 0};
        for (uint32_t y = 0; y < kSize; ++y) {
            for (uint32_t x = 0; x < kSize; ++x) {
                if (redAt(pixels, x, y) > 100) {
                    ++(y < kSize / 2 ? halves.first : halves.second);
                }
            }
        }
        return halves;
    };

    const auto reversed = brightHalves(drawFrame(/*bReverseY=*/true, /*bUseSceneCategory=*/false, /*bClipTopHalf=*/true));
    EXPECT_GT(reversed.first, 0u) << "a reversed viewport flipped the clip into the bottom half: the top half is empty";
    EXPECT_EQ(reversed.second, 0u) << "a reversed viewport must not move the clip out of the requested half";

    const auto upright = brightHalves(drawFrame(/*bReverseY=*/false, /*bUseSceneCategory=*/false, /*bClipTopHalf=*/true));
    EXPECT_EQ(upright.first, 0u) << "an upright viewport needs the row flip: without it the clip stays in the wrong half";
    EXPECT_GT(upright.second, 0u);
}

#endif

} // namespace ya
