#include "RHI/Core/CommandBuffer.h"
#include "RHI/Core/FrameBuffer.h"
#include "RHI/Core/Pipeline.h"
#include "RHI/Core/RenderPass.h"
#include "RHI/NativeWindow.h"
#include "RHI/Render.h"

#include <gtest/gtest.h>

#include <array>
#include <cstdio>
#include <format>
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

/// A hand-written program, deliberately not an engine shader: it exercises the
/// text-to-program step without going through the Slang translator, so a failure here is
/// attributable to this step. Engine shaders reach the backend through
/// GLProgramFromDescTest instead.
const char* kVertexGLSL = R"(#version 410 core
layout(location = 0) in vec2 aPosition;
void main()
{
    gl_Position = vec4(aPosition, 0.0, 1.0);
}
)";

const char* kFragmentGLSL = R"(#version 410 core
out vec4 fragColor;
void main()
{
    fragColor = vec4(1.0, 0.25, 0.0, 1.0);
}
)";

GLuint framebufferBinding()
{
    GLint bound = 0;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &bound);
    return static_cast<GLuint>(bound);
}

} // namespace

/// The resource layer of this backend: the objects that make a pass a pass.
///
/// The #version in the hand-written sources is 410 because that is what this
/// machine's context accepts; a source above the context version is refused by
/// name (see NamesTheGLSLVersionItCannotCompile), not compiled into garbage.
class GLRenderPassFrameBufferTest : public ::testing::Test
{
  protected:
    void SetUp() override
    {
        ASSERT_TRUE(_window.init());
        ASSERT_TRUE(_window.recreate(WindowCreateInfo{
            .renderAPI = ERenderAPI::OpenGL,
            .title     = "GLRenderPassFrameBufferTest",
            .width     = 64,
            .height    = 64,
        }));
        RenderCreateInfo ci;
        ci.renderAPI = ERenderAPI::OpenGL;
        ci.startupSurfaces.push_back(StartupSurfaceDesc{
            .window      = &_window,
            .swapchainCI = SwapchainCreateInfo{.bVsync = false},
        });
        _render.reset(IRender::create(ci));
        ASSERT_NE(_render, nullptr);
        ASSERT_TRUE(_render->init(ci));
        ASSERT_TRUE(ya::test::loadGLEntryPoints());

        // The device-level answers this suite reads (the state cache, the GLSL
        // version) belong to GLRender; IRender deliberately exposes none of them.
        _gl = dynamic_cast<GLRender*>(_render.get());
        ASSERT_NE(_gl, nullptr);
    }

    void TearDown() override
    {
        if (_render != nullptr) {
            // The context goes before the window that owns it.
            _render->destroy();
            _render.reset();
        }
        _window.destroy();
    }

    SDLNativeWindow          _window;
    std::unique_ptr<IRender> _render;
    GLRender*                _gl = nullptr;
};

/// Acceptance 1: a 4x4 RGBA8 framebuffer, cleared through a render pass, read back
/// byte for byte at the four corners and the centre.
TEST_F(GLRenderPassFrameBufferTest, ClearsAFourByFourTargetByteExact)
{
    IRenderResourceFactory* factory = _render->getResourceFactory();
    ASSERT_NE(factory, nullptr);

    std::shared_ptr<IImage> image = factory->createImage(ImageCreateInfo{
        .label       = "GLFrameBufferTestTarget",
        .format      = EFormat::R8G8B8A8_UNORM,
        .extent      = {.width = 4, .height = 4, .depth = 1},
        .mipLevels   = 1,
        .arrayLayers = 1,
        .usage       = static_cast<EImageUsage::T>(EImageUsage::ColorAttachment | EImageUsage::Sampled),
    });
    ASSERT_NE(image, nullptr);

    FrameBufferCreateInfo frameBufferCI;
    frameBufferCI.label  = "GLFrameBufferTest";
    frameBufferCI.width  = 4;
    frameBufferCI.height = 4;
    frameBufferCI.colorImages.push_back(image);

    stdptr<IFrameBuffer> frameBuffer = IFrameBuffer::create(_render.get(), frameBufferCI);
    ASSERT_NE(frameBuffer, nullptr) << "IFrameBuffer::create(OpenGL) must produce a framebuffer";
    EXPECT_EQ(frameBuffer->getExtent().width, 4u);
    EXPECT_EQ(frameBuffer->getExtent().height, 4u);

    const GLuint fbo = static_cast<GLuint>(reinterpret_cast<uintptr_t>(frameBuffer->getHandle()));
    EXPECT_NE(fbo, 0u) << "the framebuffer handle is the FBO name a pass binds";

    RenderPassCreateInfo passCI;
    passCI.label = "GLFrameBufferTestPass";
    passCI.attachments.push_back(AttachmentDescription{
        .format  = EFormat::R8G8B8A8_UNORM,
        .loadOp  = EAttachmentLoadOp::Clear,
        .storeOp = EAttachmentStoreOp::Store,
    });

    IRenderSurfaceContext* surface = _render->findSurface(_window);
    ASSERT_NE(surface, nullptr);
    ASSERT_NE(surface->getSwapchain(), nullptr);
    std::shared_ptr<IRenderPass> pass = IRenderPass::create(_render.get(), *surface->getSwapchain(), passCI);
    ASSERT_NE(pass, nullptr) << "IRenderPass::create(OpenGL) must produce a pass";
    EXPECT_EQ(pass->getAttachmentCount(), 1u);
    EXPECT_EQ(pass->getDepthFormat(), EFormat::Undefined) << "a colour-only pass has no depth format";

    std::vector<std::shared_ptr<CommandBuffer>> buffers;
    _render->allocateCommandBuffers(1, buffers);
    ASSERT_EQ(buffers.size(), 1u);
    CommandBuffer& cmd = *buffers.front();
    _render->beginRecordedFrame();
    ASSERT_TRUE(cmd.begin());

    const Extent2D                extent{.width = 4, .height = 4};
    const std::vector<ClearValue> clears{ClearValue(26.0f / 255.0f, 51.0f / 255.0f, 77.0f / 255.0f, 1.0f)};

    pass->begin(&cmd, frameBuffer.get(), extent, clears);
    // The cache and the context must agree: every bind in this backend goes through
    // GLState, because there is only one context and an out-of-band bind would leave
    // the next use believing a different framebuffer is current.
    EXPECT_EQ(_gl->state().framebuffer(), fbo);
    EXPECT_EQ(framebufferBinding(), fbo);
    GLint viewport[4] = {0, 0, 0, 0};
    glGetIntegerv(GL_VIEWPORT, viewport);
    EXPECT_EQ(viewport[2], 4);
    EXPECT_EQ(viewport[3], 4);

    // Binding the same pass again is not a no-op for the test: it is the case where a
    // cache that had drifted would show up as a disagreement.
    pass->begin(&cmd, frameBuffer.get(), extent, clears);
    EXPECT_EQ(_gl->state().framebuffer(), fbo);
    EXPECT_EQ(framebufferBinding(), fbo);

    std::array<unsigned char, 4 * 4 * 4> pixels{};
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, 4, 4, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
    EXPECT_EQ(glGetError(), GLenum(GL_NO_ERROR)) << "the readback itself must be a legal call";

    // The literals are k/255, the byte the driver writes whether it truncates or rounds.
    // 0.1f and 0.3f would be 25.5 and 76.5, where those two disagree.
    const auto expectClear = [&pixels](uint32_t x, uint32_t y)
    {
        const std::size_t at = (static_cast<std::size_t>(y) * 4 + x) * 4;
        EXPECT_EQ(pixels[at + 0], 26) << "clear red at " << x << "," << y;
        EXPECT_EQ(pixels[at + 1], 51) << "clear green at " << x << "," << y;
        EXPECT_EQ(pixels[at + 2], 77) << "clear blue at " << x << "," << y;
        EXPECT_EQ(pixels[at + 3], 255) << "clear alpha at " << x << "," << y;
    };

    // GL's texel origin is bottom-left, so all four corners are checked: a wrong
    // orientation still fills the middle.
    expectClear(0, 0);
    expectClear(3, 0);
    expectClear(0, 3);
    expectClear(3, 3);
    expectClear(2, 2);

    // Every one of the 16 texels, not only the anchors: a 4x4 target that is 15/16
    // cleared is a bug no anchor would show.
    for (uint32_t y = 0; y < 4; ++y) {
        for (uint32_t x = 0; x < 4; ++x) {
            expectClear(x, y);
        }
    }

    pass->end(&cmd);
    EXPECT_EQ(_gl->state().framebuffer(), 0u) << "a closed pass leaves the window's framebuffer bound";
    EXPECT_EQ(framebufferBinding(), 0u);
    ASSERT_TRUE(cmd.end());

    std::printf("GLRenderPassFrameBufferTest: fbo=%u extent=4x4 texel=(%u,%u,%u,%u)\n", fbo, pixels[0], pixels[1], pixels[2], pixels[3]);
}

/// A load-op clear belongs to one draw-buffer index. Clearing twice with glClear would
/// paint every attachment with the last colour, which is invisible in the single-target
/// scenes and wrong the first time a pass writes two outputs.
TEST_F(GLRenderPassFrameBufferTest, ClearsEachColorAttachmentToItsOwnValue)
{
    IRenderResourceFactory* factory = _render->getResourceFactory();
    ASSERT_NE(factory, nullptr);

    const auto makeTarget = [factory](const char* label)
    {
        return factory->createImage(ImageCreateInfo{
            .label       = label,
            .format      = EFormat::R8G8B8A8_UNORM,
            .extent      = {.width = 4, .height = 4, .depth = 1},
            .mipLevels   = 1,
            .arrayLayers = 1,
            .usage       = static_cast<EImageUsage::T>(EImageUsage::ColorAttachment | EImageUsage::Sampled),
        });
    };
    std::shared_ptr<IImage> color0 = makeTarget("GLMRTColor0");
    std::shared_ptr<IImage> color1 = makeTarget("GLMRTColor1");
    ASSERT_NE(color0, nullptr);
    ASSERT_NE(color1, nullptr);
    std::shared_ptr<IImageView> view0 = factory->createImageView(color0, ImageViewCreateInfo{});
    std::shared_ptr<IImageView> view1 = factory->createImageView(color1, ImageViewCreateInfo{});
    ASSERT_NE(view0, nullptr);
    ASSERT_NE(view1, nullptr);

    std::vector<std::shared_ptr<CommandBuffer>> buffers;
    _render->allocateCommandBuffers(1, buffers);
    ASSERT_EQ(buffers.size(), 1u);
    CommandBuffer& cmd = *buffers.front();
    _render->beginRecordedFrame();
    ASSERT_TRUE(cmd.begin());

    RenderingInfo rendering;
    rendering.attachments.renderArea = Rect2D{.pos = glm::vec2(0.0f), .extent = glm::vec2(4.0f)};
    rendering.attachments.colors.push_back(RenderAttachment{
        .image      = color0.get(),
        .imageView  = view0.get(),
        .loadOp     = EAttachmentLoadOp::Clear,
        .storeOp    = EAttachmentStoreOp::Store,
        .clearValue = ClearValue(26.0f / 255.0f, 51.0f / 255.0f, 77.0f / 255.0f, 1.0f),
    });
    rendering.attachments.colors.push_back(RenderAttachment{
        .image      = color1.get(),
        .imageView  = view1.get(),
        .loadOp     = EAttachmentLoadOp::Clear,
        .storeOp    = EAttachmentStoreOp::Store,
        .clearValue = ClearValue(102.0f / 255.0f, 128.0f / 255.0f, 153.0f / 255.0f, 1.0f),
    });
    cmd.beginRendering(rendering);
    cmd.endRendering(rendering);
    ASSERT_TRUE(cmd.end());
    _render->waitIdle();

    const auto readTexture = [](const IImage* image, uint32_t x, uint32_t y)
    {
        const auto* glImage = static_cast<const OpenGLImage*>(image);
        std::array<unsigned char, 4 * 4 * 4> pixels{};
        if (glImage == nullptr)
        {
            return std::array<int, 4>{0, 0, 0, 0};
        }
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(glImage->glTarget(), glImage->glHandle());
        glPixelStorei(GL_PACK_ALIGNMENT, 1);
        glGetTexImage(glImage->glTarget(), 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
        const std::size_t at = (static_cast<std::size_t>(y) * 4 + x) * 4;
        return std::array<int, 4>{pixels[at + 0], pixels[at + 1], pixels[at + 2], pixels[at + 3]};
    };

    const auto first  = readTexture(color0.get(), 1, 1);
    const auto second = readTexture(color1.get(), 1, 1);
    EXPECT_EQ(first, (std::array<int, 4>{26, 51, 77, 255}));
    EXPECT_EQ(second, (std::array<int, 4>{102, 128, 153, 255}));
}

/// Acceptance 2: a minimal GLSL program builds a pipeline, and binding it applies the
/// descriptor's fixed-function state -- not just "bind did not crash".
TEST_F(GLRenderPassFrameBufferTest, BuildsAndBindsAMinimalProgram)
{
    GraphicsPipelineCreateInfo ci{};
    ci.primitiveType                       = EPrimitiveType::TriangleList;
    ci.rasterizationState.cullMode         = ECullMode::Front;
    ci.rasterizationState.frontFace        = EFrontFaceType::ClockWise;
    ci.depthStencilState.bDepthTestEnable  = true;
    ci.depthStencilState.bDepthWriteEnable = true;
    ci.depthStencilState.depthCompareOp    = ECompareOp::GreaterOrEqual;
    ci.colorBlendState.attachments.push_back(ColorBlendAttachmentState{
        .bBlendEnable        = true,
        .srcColorBlendFactor = EBlendFactor::One,
        .dstColorBlendFactor = EBlendFactor::OneMinusSrcAlpha,
        .colorBlendOp        = EBlendOp::Add,
        .srcAlphaBlendFactor = EBlendFactor::One,
        .dstAlphaBlendFactor = EBlendFactor::OneMinusSrcAlpha,
        .alphaBlendOp        = EBlendOp::Add,
    });

    const GLProgramSource source{
        .label        = "GLPipelineTestMinimal",
        .vertexGLSL   = kVertexGLSL,
        .fragmentGLSL = kFragmentGLSL,
    };
    std::shared_ptr<GLGraphicsPipeline> pipeline = GLGraphicsPipeline::createFromSource(_render.get(), source, ci);
    ASSERT_NE(pipeline, nullptr) << "a minimal GLSL program must build a pipeline";
    EXPECT_NE(pipeline->program(), 0u);
    EXPECT_NE(pipeline->vertexArray(), 0u);
    EXPECT_EQ(pipeline->getName(), "GLPipelineTestMinimal");

    // Bind through the RHI's command path, so the sink's delegation to the pipeline
    // is part of what is verified (the sink used to apply this state itself).
    std::vector<std::shared_ptr<CommandBuffer>> buffers;
    _render->allocateCommandBuffers(1, buffers);
    ASSERT_EQ(buffers.size(), 1u);
    CommandBuffer& cmd = *buffers.front();
    _render->beginRecordedFrame();
    ASSERT_TRUE(cmd.begin());
    cmd.bindPipeline(pipeline.get());
    ASSERT_TRUE(cmd.end()) << "the flush must replay the recorded bind";

    GLint currentProgram = 0;
    glGetIntegerv(GL_CURRENT_PROGRAM, &currentProgram);
    EXPECT_EQ(static_cast<GLuint>(currentProgram), pipeline->program());
    EXPECT_EQ(_gl->state().program(), pipeline->program()) << "the device state cache must agree with GL";

    GLint currentVertexArray = 0;
    glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &currentVertexArray);
    EXPECT_EQ(static_cast<GLuint>(currentVertexArray), pipeline->vertexArray());

    GLint cullFace = 0;
    glGetIntegerv(GL_CULL_FACE_MODE, &cullFace);
    EXPECT_EQ(glIsEnabled(GL_CULL_FACE), GL_TRUE);
    EXPECT_EQ(static_cast<GLenum>(cullFace), GLenum(GL_FRONT));

    // Scene geometry is not flipped (see setSceneViewport), so the descriptor's winding
    // sign is the one GL applies directly. Getting this backwards culls exactly the
    // geometry the caller wanted to keep.
    GLint frontFace = 0;
    glGetIntegerv(GL_FRONT_FACE, &frontFace);
    EXPECT_EQ(static_cast<GLenum>(frontFace), GLenum(GL_CW));

    GLint depthFunc = 0;
    glGetIntegerv(GL_DEPTH_FUNC, &depthFunc);
    EXPECT_EQ(glIsEnabled(GL_DEPTH_TEST), GL_TRUE);
    EXPECT_EQ(static_cast<GLenum>(depthFunc), GLenum(GL_GEQUAL));

    EXPECT_EQ(glIsEnabled(GL_BLEND), GL_TRUE) << "the descriptor enables blending";
    GLint blendSourceRGB = 0;
    glGetIntegerv(GL_BLEND_SRC_RGB, &blendSourceRGB);
    EXPECT_EQ(static_cast<GLenum>(blendSourceRGB), GLenum(GL_ONE));
    GLint blendDestinationRGB = 0;
    glGetIntegerv(GL_BLEND_DST_RGB, &blendDestinationRGB);
    EXPECT_EQ(static_cast<GLenum>(blendDestinationRGB), GLenum(GL_ONE_MINUS_SRC_ALPHA));

    EXPECT_EQ(glGetError(), GLenum(GL_NO_ERROR));
}

/// Acceptance 3: a source that needs a higher language version is refused BY NAME,
/// with the version it needs and the one this context accepts -- not compiled into a
/// pipeline that is broken in a way the frame cannot show. (The refusals name both
/// numbers; run this test with --gtest_print_time to see no GL program was created.)
TEST_F(GLRenderPassFrameBufferTest, NamesTheGLSLVersionItCannotCompile)
{
    const uint32_t         contextVersion = _gl->glslVersion();
    const gl::EGlslDialect dialect        = _gl->glslDialect();
    ASSERT_EQ(dialect, gl::EGlslDialect::Desktop) << "this test describes a desktop core context";
    ASSERT_GE(contextVersion, 330u) << "the backend's floor is GL 3.3 / GLSL 330";

    const uint32_t    required = contextVersion + 50;
    const std::string newer    = std::format("#version {}\nlayout(location = 0) in vec2 aPosition;\nvoid main() {{ "
                                             "gl_Position = vec4(aPosition, 0.0, 1.0); }}\n",
                                             required);

    const std::string refusal = gl::glslSourceRefusal(newer.c_str(), "GLPipelineTestNewer", dialect, contextVersion);
    ASSERT_FALSE(refusal.empty()) << "a source above the context's version must be refused, not compiled";
    EXPECT_NE(refusal.find(std::to_string(required)), std::string::npos)
        << "the refusal must name the version the source needs: " << refusal;
    EXPECT_NE(refusal.find(std::to_string(contextVersion)), std::string::npos)
        << "the refusal must name the version this context accepts: " << refusal;

    // And the pipeline path takes the same decision instead of building something.
    const GLProgramSource source{.label = "GLPipelineTestNewer", .vertexGLSL = newer, .fragmentGLSL = kFragmentGLSL};
    EXPECT_EQ(GLGraphicsPipeline::createFromSource(_render.get(), source, GraphicsPipelineCreateInfo{}), nullptr)
        << "a program the context cannot compile must not be reported as a pipeline";

    // The dialect is the other half of the same question, and gets its own wording.
    const std::string dialectRefusal =
        gl::glslSourceRefusal("#version 300 es\nvoid main() {}\n", "GLPipelineTestEs", dialect, contextVersion);
    ASSERT_FALSE(dialectRefusal.empty()) << "an ESSL source cannot be compiled by a desktop context";
    EXPECT_NE(dialectRefusal.find("ESSL"), std::string::npos) << dialectRefusal;
    EXPECT_NE(dialectRefusal.find("desktop GLSL"), std::string::npos) << dialectRefusal;

    // A source with no version line at all is refused for the same reason: a core
    // profile would compile it as GLSL 110.
    const std::string missingVersion =
        gl::glslSourceRefusal("void main() {}\n", "GLPipelineTestNoVersion", dialect, contextVersion);
    ASSERT_FALSE(missingVersion.empty()) << "a source with no #version cannot declare what it needs";
    EXPECT_NE(missingVersion.find("#version"), std::string::npos) << missingVersion;

    std::printf("GLRenderPassFrameBufferTest: context GLSL %u, refused a source that needs %u: %s\n", contextVersion, required, refusal.c_str());
}

/// The evidence that framebuffer binding goes through the device's state cache, which
/// is what keeps "which FBO is current" a single truth.
///
/// GL cannot count calls, so a skipped bind is proved through its consequence: binding
/// a DELETED framebuffer name raises GL_INVALID_OPERATION. Re-using a name the cache
/// already holds therefore raises nothing exactly when no call was issued.
TEST_F(GLRenderPassFrameBufferTest, StateCacheIsTheOnlyFramebufferAuthority)
{
    GLuint probe = 0;
    glGenFramebuffers(1, &probe);
    ASSERT_NE(probe, 0u);

    _gl->state().useFramebuffer(probe);
    EXPECT_EQ(framebufferBinding(), probe);
    EXPECT_EQ(_gl->state().framebuffer(), probe);

    // Deleted behind the cache's back: GL drops the binding to 0, and the name becomes
    // illegal to bind again.
    glDeleteFramebuffers(1, &probe);
    EXPECT_EQ(framebufferBinding(), 0u);
    while (glGetError() != GL_NO_ERROR) {
    }

    _gl->state().useFramebuffer(probe);
    EXPECT_EQ(glGetError(), GLenum(GL_NO_ERROR))
        << "the cache re-bound a deleted name, so framebuffer binding bypassed GLState";

    _gl->state().useFramebuffer(0);
    EXPECT_EQ(framebufferBinding(), 0u);
    EXPECT_EQ(glGetError(), GLenum(GL_NO_ERROR));
}

/// GL has no push-constant stage and GL 4.1 will not grow one: that is what the device capability
/// answers, and it stays false. The layout still exists, because this backend carries the ranges
/// another way -- the program writes each member as a uniform value -- and the query that says so
/// is separate. A caller that read only the device fact would skip the pass's parameters, which is
/// why the two questions are asked in that order (GLPushConstantTest draws what it produces).
TEST_F(GLRenderPassFrameBufferTest, PushConstantLayoutIsCarriedByTheProgram)
{
    EXPECT_FALSE(_render->getCapabilities().pushConstant);
    EXPECT_FALSE(_render->supportsPushConstants());
    EXPECT_TRUE(_render->emulatesPushConstants());

    const std::shared_ptr<IPipelineLayout> layout = IPipelineLayout::create(
        _render.get(),
        "GLPushConstant_TestLayout",
        {PushConstantRange{.offset = 0, .size = 16, .stageFlags = EShaderStage::Vertex}},
        {});
    ASSERT_NE(layout, nullptr)
        << "the emulation is what turns the range into uniforms; refusing here would make it unreachable";
    const auto* glLayout = dynamic_cast<const GLPipelineLayout*>(layout.get());
    ASSERT_NE(glLayout, nullptr);
    ASSERT_EQ(glLayout->pushConstants().size(), 1u);
    EXPECT_EQ(glLayout->pushConstants().front().size, 16u);
    EXPECT_EQ(glLayout->pushConstants().front().stageFlags, EShaderStage::Vertex);
}

/// 675: the frame path asks the device whether the work was submitted, and GL has an answer.
///
/// GL replays a recording at record time, so by the time submitFrame runs the work has landed and
/// there is nothing left to refuse: the answer is true, and the recording's own close answers for
/// the stream. The other half of the interface -- a submission that fails, and a frame that is
/// therefore not presented -- is FrameSubmissionTest, which needs no device.
TEST_F(GLRenderPassFrameBufferTest, AnswersWhetherTheSubmittedFrameLanded)
{
    std::vector<std::shared_ptr<CommandBuffer>> buffers;
    _render->allocateCommandBuffers(1, buffers);
    ASSERT_FALSE(buffers.empty());
    CommandBuffer& command = *buffers.front();

    _render->beginRecordedFrame();
    ASSERT_TRUE(command.begin());
    command.setViewport(0.0f, 0.0f, 16.0f, 16.0f, 0.0f, 1.0f);
    EXPECT_TRUE(command.end()) << "closing the recording answers whether its work landed";

    _render->beginRecordedFrame();
    EXPECT_TRUE(_render->submitFrame({}, {}, {}))
        << "GL executes at record time: the submission has nothing left to refuse";
    _render->waitIdle();
}


/// A mip-per-pass chain (the IBL prefilter writes one level per pass) needs every pass to land
/// in the level its view names. This backend attached level 0 for all of them, so seven passes
/// wrote level 0 and the rest stayed undefined; nothing here rendered above mip 0, so a
/// cross-backend image compare was the only thing that ever saw it.
TEST_F(GLRenderPassFrameBufferTest, RendersIntoTheMipTheViewNames)
{
    IRenderResourceFactory* factory = _render->getResourceFactory();
    ASSERT_NE(factory, nullptr);

    constexpr uint32_t kMips = 3;
    std::shared_ptr<IImage> image = factory->createImage(ImageCreateInfo{
        .label       = "GLMipTarget",
        .format      = EFormat::R8G8B8A8_UNORM,
        .extent      = {.width = 4, .height = 4, .depth = 1},
        .mipLevels   = kMips,
        .arrayLayers = 1,
        .usage       = static_cast<EImageUsage::T>(EImageUsage::ColorAttachment | EImageUsage::Sampled),
    });
    ASSERT_NE(image, nullptr);

    constexpr uint32_t kMip = 2;
    std::shared_ptr<IImageView> mipView = factory->createImageView(
        image,
        ImageViewCreateInfo{.baseMipLevel = kMip, .levelCount = 1});
    ASSERT_NE(mipView, nullptr);

    std::vector<std::shared_ptr<CommandBuffer>> buffers;
    _render->allocateCommandBuffers(1, buffers);
    ASSERT_EQ(buffers.size(), 1u);
    CommandBuffer& cmd = *buffers.front();
    _render->beginRecordedFrame();
    ASSERT_TRUE(cmd.begin());

    RenderingInfo rendering;
    rendering.attachments.renderArea = Rect2D{.pos = glm::vec2(0.0f), .extent = glm::vec2(4.0f)};
    rendering.attachments.colors.push_back(RenderAttachment{
        .image      = image.get(),
        .imageView  = mipView.get(),
        .loadOp     = EAttachmentLoadOp::Clear,
        .storeOp    = EAttachmentStoreOp::Store,
        .clearValue = ClearValue(0.25f, 0.5f, 0.75f, 1.0f),
    });
    cmd.beginRendering(rendering);
    cmd.endRendering(rendering);
    ASSERT_TRUE(cmd.end());
    _render->waitIdle();

    const auto* glImage = static_cast<const OpenGLImage*>(image.get());
    ASSERT_NE(glImage, nullptr);
    const auto readMip = [glImage](uint32_t mip)
    {
        std::array<unsigned char, 4> pixel{};
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(glImage->glTarget(), glImage->glHandle());
        glPixelStorei(GL_PACK_ALIGNMENT, 1);
        glGetTexImage(glImage->glTarget(), static_cast<GLint>(mip), GL_RGBA, GL_UNSIGNED_BYTE, pixel.data());
        return std::array<int, 4>{pixel[0], pixel[1], pixel[2], pixel[3]};
    };

    const std::array<int, 4> named = readMip(kMip);
    EXPECT_EQ(named[3], 255) << "the pass must write the level its view names";
    EXPECT_NEAR(named[0], 64, 2);
    EXPECT_NEAR(named[1], 128, 2);
    EXPECT_NEAR(named[2], 191, 2);

    const std::array<int, 4> level0 = readMip(0);
    const bool landedInLevelZero = level0[3] == 255 && std::abs(level0[0] - 64) <= 2 &&
                                   std::abs(level0[1] - 128) <= 2 && std::abs(level0[2] - 191) <= 2;
    EXPECT_FALSE(landedInLevelZero) << "a pass bound to mip 2 must not write level 0";
}
#endif // YA_HAVE_GL_BACKEND

} // namespace ya
