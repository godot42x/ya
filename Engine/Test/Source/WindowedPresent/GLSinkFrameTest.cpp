#include "RHI/Core/CommandBuffer.h"
#include "RHI/Core/PresentFrame.h"
#include "RHI/NativeWindow.h"
#include "RHI/Render.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <fstream>
#include <set>
#include <vector>

#if YA_HAVE_GL_BACKEND
    #include "GLPipeline.h"
    #include "GLRender.h"
    #include "OpenGLImage.h"
    #include "glad/glad.h"
#endif

namespace ya
{

#if YA_HAVE_GL_BACKEND

namespace
{

constexpr uint32_t kSize = 256;

/// A hand-written GLSL pair, deliberately NOT an engine shader: engine shaders
/// are Slang -> SPIR-V, and GL consumes GLSL from the compatible-pipeline bake,
/// which does not exist yet. This program exists to prove the device's command
/// path (record -> flush -> replay -> rasterize -> read back), not to be the
/// GL renderer. The bake replaces it; nothing in it is a shader model.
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

bool createGLWindow(SDLNativeWindow& window, const char* title)
{
    if (!window.init()) {
        return false;
    }
    return window.recreate(WindowCreateInfo{
        .renderAPI = ERenderAPI::OpenGL,
        .title     = title,
        .width     = 320,
        .height    = 240,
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

/// The device step's real frame: a window with a GL context, a target image, a
/// vertex buffer and a program, recorded through the RHI's CommandBuffer,
/// injected through ICommandSink, rasterized by GL, read back with glReadPixels'
/// sibling (glGetTexImage) and presented by the swap.
///
/// The triangle is a smoke test of the device and the sink. It says nothing
/// about a "GL renderer": no engine shader, no descriptor set, no depth, no
/// multi-pass. Its value is that every one of those later pieces plugs into
/// this exact path.
TEST(GLSinkFrame, RecordsDrawsReadsBackAndPresentsThroughTheRHI)
{
    SDLNativeWindow window;
    ASSERT_TRUE(createGLWindow(window, "GLSinkFrameTest"));

    RenderCreateInfo ci;
    ci.renderAPI = ERenderAPI::OpenGL;
    ci.startupSurfaces.push_back(StartupSurfaceDesc{
        .window      = &window,
        .swapchainCI = SwapchainCreateInfo{.bVsync = false},
    });

    std::unique_ptr<IRender> render{IRender::create(ci)};
    ASSERT_NE(render, nullptr) << "IRender::create(OpenGL) must return a device when the backend is compiled in";
    ASSERT_TRUE(render->init(ci));
    EXPECT_FALSE(render->getDeviceInfo().name.empty());
    EXPECT_FALSE(render->getCapabilities().storageBuffer)
        << "the compatible-pipeline target has no SSBO; claiming one would invite passes GL cannot run";
    EXPECT_FALSE(render->getCapabilities().computeShader);

    IRenderResourceFactory* factory = render->getResourceFactory();
    ASSERT_NE(factory, nullptr);

    std::shared_ptr<IImage> image = factory->createImage(ImageCreateInfo{
        .label       = "GLSinkFrameTarget",
        .format      = EFormat::R8G8B8A8_UNORM,
        .extent      = {.width = kSize, .height = kSize, .depth = 1},
        .usage       = static_cast<EImageUsage::T>(EImageUsage::ColorAttachment | EImageUsage::Sampled),
        .mipLevels   = 1,
        .arrayLayers = 1,
    });
    ASSERT_NE(image, nullptr);
    std::shared_ptr<IImageView> view = factory->createImageView(image, ImageViewCreateInfo{});
    ASSERT_NE(view, nullptr);

    const float positions[] = {
        -0.8f,
        -0.8f,
        0.8f,
        -0.8f,
        0.0f,
        0.8f,
    };
    std::shared_ptr<IBuffer> vertexBuffer = factory->createBuffer(BufferCreateInfo{
        .label       = "GLSinkFrameVertices",
        .size        = sizeof(positions),
        .usage       = EBufferUsage::VertexBuffer,
        .memoryUsage = EMemoryUsage::CpuToGpu,
    });
    ASSERT_NE(vertexBuffer, nullptr);
    ASSERT_TRUE(vertexBuffer->writeData(positions, sizeof(positions), 0));

    GraphicsPipelineCreateInfo pipelineCI{};
    pipelineCI.primitiveType               = EPrimitiveType::TriangleList;
    pipelineCI.rasterizationState.cullMode = ECullMode::None;
    pipelineCI.shaderDesc.vertexAttributes = {
        VertexAttribute{.bufferSlot = 0, .location = 0, .format = EVertexAttributeFormat::Float32x2, .offset = 0},
    };
    pipelineCI.shaderDesc.vertexBufferDescs = {
        VertexBufferDescription{.slot = 0, .pitch = 2 * sizeof(float), .inputRate = EVertexInputRate::Vertex},
    };
    const GLProgramSource pipelineSource{
        .label        = "GLSinkFrameSmoke",
        .vertexGLSL   = kVertexGLSL,
        .fragmentGLSL = kFragmentGLSL,
    };
    std::shared_ptr<GLGraphicsPipeline> pipeline =
        GLGraphicsPipeline::createFromSource(render.get(), pipelineSource, pipelineCI);
    ASSERT_NE(pipeline, nullptr);

    std::vector<std::shared_ptr<CommandBuffer>> buffers;
    render->allocateCommandBuffers(1, buffers);
    ASSERT_EQ(buffers.size(), 1u);
    CommandBuffer& cmd = *buffers.front();

    render->beginRecordedFrame();
    ASSERT_TRUE(cmd.begin());

    const ClearValue clear(0.1f, 0.2f, 0.3f, 1.0f);
    RenderingInfo    rendering;
    rendering.attachments.renderArea = Rect2D{.pos = glm::vec2(0.0f), .extent = glm::vec2(kSize, kSize)};
    rendering.attachments.colors.push_back(RenderAttachment{
        .image      = image.get(),
        .imageView  = view.get(),
        .loadOp     = EAttachmentLoadOp::Clear,
        .storeOp    = EAttachmentStoreOp::Store,
        .clearValue = clear,
    });

    cmd.beginRendering(rendering);
    cmd.setViewport(0.0f, 0.0f, static_cast<float>(kSize), static_cast<float>(kSize), 0.0f, 1.0f);
    cmd.bindPipeline(pipeline.get());
    cmd.bindVertexBuffer(0, vertexBuffer.get(), 0);
    cmd.draw(3, 1, 0, 0);
    cmd.endRendering(rendering);
    ASSERT_TRUE(cmd.end()) << "the flush must replay the recorded commands";

    render->waitIdle();
    const std::vector<unsigned char> pixels = readTextureRGBA(*image, kSize);
    ASSERT_EQ(pixels.size(), static_cast<std::size_t>(kSize) * kSize * 4);

    const auto pixelAt = [&pixels](uint32_t x, uint32_t y)
    {
        const std::size_t index = (static_cast<std::size_t>(y) * kSize + x) * 4;
        return std::array<int, 4>{pixels[index], pixels[index + 1], pixels[index + 2], pixels[index + 3]};
    };

    // Clear 0.1/0.2/0.3 is 25.5/51/76.5 in UNORM, which the spec rounds to
    // 26/51/77; the fragment writes 1.0/0.25/0.0, exactly 255/64/0.
    constexpr std::array<int, 3> kClearColor{26, 51, 77};
    constexpr std::array<int, 3> kTriangleColor{255, 64, 0};

    // The picture is two colours and nothing else: everything cleared, one
    // triangle. A mean, a max and a "mostly non-black" threshold accepted both a
    // right frame and a wrong one (a frame with a clear but no draw passes all
    // three), which is why they are gone. Counting is over RGB here; the alpha
    // byte is 255 everywhere and including it moves every average -- that
    // mixing is what made two runs of this very test report 68.80 and 115.35
    // for the same image. Both are printed below so the two families of numbers
    // can never be compared as if they were the same measurement.
    std::set<std::array<int, 3>> distinctColors;
    std::size_t                  trianglePixels = 0;
    std::size_t                  nonBlackPixels = 0;
    std::size_t                  rgbaNonZero    = 0;
    std::array<double, 3>        channelSum{0.0, 0.0, 0.0};
    double                       rgbaByteSum = 0.0;
    int                          maxChannel  = 0;
    for (uint32_t y = 0; y < kSize; ++y) {
        for (uint32_t x = 0; x < kSize; ++x) {
            const std::array<int, 4> texel = pixelAt(x, y);
            const std::array<int, 3> rgb{texel[0], texel[1], texel[2]};
            distinctColors.insert(rgb);
            if (rgb == kTriangleColor) {
                ++trianglePixels;
            }
            if (rgb[0] != 0 || rgb[1] != 0 || rgb[2] != 0) {
                ++nonBlackPixels;
            }
            for (int c = 0; c < 3; ++c) {
                channelSum[c] += rgb[c];
                maxChannel = std::max(maxChannel, rgb[c]);
            }
            for (int c = 0; c < 4; ++c) {
                rgbaByteSum += texel[c];
                if (texel[c] != 0) {
                    ++rgbaNonZero;
                }
            }
        }
    }

    const double pixelCount = static_cast<double>(kSize) * kSize;
    const double rgbMean    = (channelSum[0] + channelSum[1] + channelSum[2]) / (3.0 * pixelCount);
    const double rgbaMean   = rgbaByteSum / (4.0 * pixelCount);
    const double coverage   = static_cast<double>(trianglePixels) / pixelCount;

    const auto expectClear = [&](uint32_t x, uint32_t y)
    {
        const std::array<int, 4> texel = pixelAt(x, y);
        EXPECT_EQ(texel[0], kClearColor[0]) << "clear red at " << x << "," << y;
        EXPECT_EQ(texel[1], kClearColor[1]) << "clear green at " << x << "," << y;
        EXPECT_EQ(texel[2], kClearColor[2]) << "clear blue at " << x << "," << y;
        EXPECT_EQ(texel[3], 255) << "clear alpha at " << x << "," << y;
    };

    // Four corners sit outside the triangle and the centre inside it. GL's texel
    // origin is bottom-left, so "the last row" is the other image corner -- all
    // four are checked because a wrong orientation would still fill the middle.
    expectClear(2, 2);
    expectClear(kSize - 3, 2);
    expectClear(2, kSize - 3);
    expectClear(kSize - 3, kSize - 3);

    const std::array<int, 4> centre = pixelAt(kSize / 2, kSize / 2);
    EXPECT_EQ(centre[0], kTriangleColor[0]) << "triangle red";
    EXPECT_EQ(centre[1], kTriangleColor[1]) << "triangle green";
    EXPECT_EQ(centre[2], kTriangleColor[2]) << "triangle blue";
    EXPECT_EQ(centre[3], 255);

    EXPECT_EQ(distinctColors.size(), 2u) << "the frame must be exactly the clear colour plus the triangle colour";
    EXPECT_EQ(nonBlackPixels, static_cast<std::size_t>(kSize) * kSize) << "every pixel was cleared; a gap is an unwritten target";
    EXPECT_EQ(maxChannel, 255);

    // Analytic NDC area: base 1.6, height 1.6, so 1.28 of the 4-unit viewport,
    // i.e. 0.32 of the pixels; the rasterizer's edge rule moves it by a few
    // per-mille (0.3175 measured). A tolerance this tight still catches "the
    // triangle was not drawn" (0.0) and "the whole frame was painted" (1.0).
    EXPECT_NEAR(coverage, 0.32, 0.005);
    for (int c = 0; c < 3; ++c) {
        const double channelMean = channelSum[c] / pixelCount;
        const double expected    = kClearColor[c] + 0.32 * (kTriangleColor[c] - kClearColor[c]);
        EXPECT_NEAR(channelMean, expected, 1.0) << "channel " << c << " mean is not clear+triangle at 0.32 coverage";
    }

    // Deliverable: a real 24-bit image for a human to look at (the checker
    // forbids physical paths outside the VFS; a /tmp test artifact is exactly
    // the case its exemption is for).
    {
        // vfs-exempt: a test artifact written to /tmp, not a package path.
        std::ofstream ppm("/tmp/ya-s4-gl-triangle.ppm", std::ios::binary);
        ppm << "P6\n"
            << kSize << " " << kSize << "\n255\n";
        for (uint32_t y = 0; y < kSize; ++y) {
            for (uint32_t x = 0; x < kSize; ++x) {
                const std::size_t index = (static_cast<std::size_t>(y) * kSize + x) * 4;
                ppm.write(reinterpret_cast<const char*>(&pixels[index]), 3);
            }
        }
    }

    // Present through the RHI: acquire, contribute the frame, submit, swap.
    IRenderSurfaceContext* surface = render->findSurface(window);
    ASSERT_NE(surface, nullptr);
    FPresentFrame frame{.surface = surface};
    ASSERT_TRUE(acquirePresentFrame(frame));
    ASSERT_TRUE(frame.acquired());
    ASSERT_TRUE(submitPresentFrame(*render, frame, {}));

    std::printf("GLSinkFrame: size=%ux%u rgbMean=%.2f rgbaByteMean=%.2f max=%d uniqueColors=%zu "
                "coverage=%.4f nonBlack=%.4f rgbaBytesNonZero=%.4f corner=(%d,%d,%d,%d) centre=(%d,%d,%d,%d)\n",
                kSize,
                kSize,
                rgbMean,
                rgbaMean,
                maxChannel,
                distinctColors.size(),
                coverage,
                static_cast<double>(nonBlackPixels) / pixelCount,
                static_cast<double>(rgbaNonZero) / (4.0 * pixelCount),
                kClearColor[0],
                kClearColor[1],
                kClearColor[2],
                255,
                centre[0],
                centre[1],
                centre[2],
                centre[3]);

    render->destroy();
}

#endif // YA_HAVE_GL_BACKEND

} // namespace ya
