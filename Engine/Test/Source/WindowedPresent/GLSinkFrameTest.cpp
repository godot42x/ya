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
    #include "GLTestSupport.h"
#endif

namespace ya
{

#if YA_HAVE_GL_BACKEND

namespace
{

constexpr uint32_t kSize = 256;

/// A hand-written GLSL pair, deliberately NOT an engine shader: engine shaders
/// are Slang -> SPIR-V, and the GLSL that reaches GL is produced by the runtime
/// translator (see GLProgramFromDescTest). This hand-written pair exists to prove the
/// device's command path (record -> flush -> replay -> rasterize -> read back) on its
/// own: nothing in it is a shader model, and a break here cannot be the translator's.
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

/// The tinted pair: the only difference from the smoke program is that the colour comes
/// from a uniform block instead of a literal, which is what makes the descriptor binding
/// observable. The block carries no binding qualifier because a GL 4.1 context has none.
const char* kTintedFragmentGLSL = R"(#version 410 core
layout(std140) uniform ColorBlock
{
    vec4 tint;
};
out vec4 fragColor;
void main()
{
    fragColor = tint;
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

/// The smoke frame, built once so the resize and teardown cases record exactly the frame
/// the first test asserts on. A second copy of the recording would let one of them drift
/// while both keep passing.
struct FSmokeFrame
{
    std::shared_ptr<IImage>             image;
    std::shared_ptr<IImageView>         view;
    std::shared_ptr<IBuffer>            vertices;
    std::shared_ptr<GLGraphicsPipeline> pipeline;
    std::shared_ptr<CommandBuffer>      command;

    static bool build(IRender& render, IRenderResourceFactory& factory, const char* label, FSmokeFrame& out)
    {
        out.image = factory.createImage(ImageCreateInfo{
            .label       = label,
            .format      = EFormat::R8G8B8A8_UNORM,
            .extent      = {.width = kSize, .height = kSize, .depth = 1},
            .mipLevels   = 1,
            .arrayLayers = 1,
            .usage       = static_cast<EImageUsage::T>(EImageUsage::ColorAttachment | EImageUsage::Sampled),
        });
        if (out.image == nullptr) {
            return false;
        }
        out.view = factory.createImageView(out.image, ImageViewCreateInfo{});
        if (out.view == nullptr) {
            return false;
        }
        const float positions[] = {-0.8f, -0.8f, 0.8f, -0.8f, 0.0f, 0.8f};
        out.vertices            = factory.createBuffer(BufferCreateInfo{
            .label       = "GLSinkFrameResizeVertices",
            .usage       = EBufferUsage::VertexBuffer,
            .size        = sizeof(positions),
            .memoryUsage = EMemoryUsage::CpuToGpu,
        });
        if (out.vertices == nullptr || !out.vertices->writeData(positions, sizeof(positions), 0)) {
            return false;
        }
        GraphicsPipelineCreateInfo pipelineCI{};
        pipelineCI.primitiveType               = EPrimitiveType::TriangleList;
        pipelineCI.rasterizationState.cullMode = ECullMode::None;
        pipelineCI.shaderDesc.vertexAttributes = {
            VertexAttribute{.bufferSlot = 0, .location = 0, .format = EVertexAttributeFormat::Float32x2, .offset = 0},
        };
        pipelineCI.shaderDesc.vertexBufferDescs = {
            VertexBufferDescription{.slot = 0, .pitch = 2 * sizeof(float), .inputRate = EVertexInputRate::Vertex},
        };
        out.pipeline = GLGraphicsPipeline::createFromSource(
            &render, GLProgramSource{.label = label, .vertexGLSL = kVertexGLSL, .fragmentGLSL = kFragmentGLSL}, pipelineCI);
        if (out.pipeline == nullptr) {
            return false;
        }
        std::vector<std::shared_ptr<CommandBuffer>> buffers;
        render.allocateCommandBuffers(1, buffers);
        if (buffers.empty()) {
            return false;
        }
        out.command = buffers.front();
        return true;
    }

    /// Records the frame, flushes it through the sink and reads the target back.
    std::vector<unsigned char> draw(IRender& render, const ClearValue& clear) const
    {
        render.beginRecordedFrame();
        if (!command->begin()) {
            return {};
        }
        RenderingInfo rendering;
        rendering.attachments.renderArea = Rect2D{.pos = glm::vec2(0.0f), .extent = glm::vec2(kSize, kSize)};
        rendering.attachments.colors.push_back(RenderAttachment{
            .image      = image.get(),
            .imageView  = view.get(),
            .loadOp     = EAttachmentLoadOp::Clear,
            .storeOp    = EAttachmentStoreOp::Store,
            .clearValue = clear,
        });
        command->beginRendering(rendering);
        command->setViewport(0.0f, 0.0f, static_cast<float>(kSize), static_cast<float>(kSize), 0.0f, 1.0f);
        command->bindPipeline(pipeline.get());
        command->bindVertexBuffer(0, vertices.get(), 0);
        command->draw(3, 1, 0, 0);
        command->endRendering(rendering);
        if (!command->end()) {
            return {};
        }
        render.waitIdle();
        return readTextureRGBA(*image, kSize);
    }
};

/// corner / centre / coverage / unique-colour assertions, in one place so the resize case
/// and the smoke case cannot disagree about what "the same frame" means.
void expectSmokeFrame(const std::vector<unsigned char>& pixels, const char* context)
{
    ASSERT_EQ(pixels.size(), static_cast<std::size_t>(kSize) * kSize * 4) << context;
    const auto pixelAt = [&pixels](uint32_t x, uint32_t y)
    {
        const std::size_t index = (static_cast<std::size_t>(y) * kSize + x) * 4;
        return std::array<int, 4>{pixels[index], pixels[index + 1], pixels[index + 2], pixels[index + 3]};
    };
    EXPECT_EQ(pixelAt(0, 0), (std::array<int, 4>{26, 51, 77, 255})) << context;
    EXPECT_EQ(pixelAt(kSize / 2, kSize / 2), (std::array<int, 4>{255, 64, 0, 255})) << context;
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
    EXPECT_EQ(distinct.size(), 2u) << context;
    const double coverage = static_cast<double>(trianglePixels) / (static_cast<double>(kSize) * kSize);
    EXPECT_NEAR(coverage, 0.3175, 0.0005) << context;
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
        .surface     = &window,
        .swapchainCI = SwapchainCreateInfo{.bVsync = false},
    });

    std::unique_ptr<IRender> render{IRender::create(ci)};
    ASSERT_NE(render, nullptr) << "IRender::create(OpenGL) must return a device when the backend is compiled in";
    ASSERT_TRUE(render->init(ci));
    ASSERT_TRUE(ya::test::loadGLEntryPoints());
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
        .mipLevels   = 1,
        .arrayLayers = 1,
        .usage       = static_cast<EImageUsage::T>(EImageUsage::ColorAttachment | EImageUsage::Sampled),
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
        .usage       = EBufferUsage::VertexBuffer,
        .size        = sizeof(positions),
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

/// The descriptor step: the fragment colour comes out of a uniform buffer that is bound
/// through a descriptor set, so changing the buffer's contents changes the frame.
///
/// A UBO is the case GL cannot express in the source: there is no layout(binding=) below
/// 4.2, so the backend points the block's GLSL name at a binding point it assigned itself.
/// The name in the descriptor layout is that join, and this test is what proves the join
/// reaches the shader -- a wrong point would leave the block at its default value, which is
/// zero, not the tint.
TEST(GLSinkFrame, BindsUniformBufferThroughDescriptorSet)
{
    SDLNativeWindow window;
    ASSERT_TRUE(createGLWindow(window, "GLSinkFrameUBOTest"));

    RenderCreateInfo ci;
    ci.renderAPI = ERenderAPI::OpenGL;
    ci.startupSurfaces.push_back(StartupSurfaceDesc{
        .surface     = &window,
        .swapchainCI = SwapchainCreateInfo{.bVsync = false},
    });

    std::unique_ptr<IRender> render{IRender::create(ci)};
    ASSERT_NE(render, nullptr);
    ASSERT_TRUE(render->init(ci));
    ASSERT_TRUE(ya::test::loadGLEntryPoints());

    IRenderResourceFactory* factory = render->getResourceFactory();
    ASSERT_NE(factory, nullptr);

    std::shared_ptr<IImage> image = factory->createImage(ImageCreateInfo{
        .label       = "GLSinkFrameUBOTarget",
        .format      = EFormat::R8G8B8A8_UNORM,
        .extent      = {.width = kSize, .height = kSize, .depth = 1},
        .mipLevels   = 1,
        .arrayLayers = 1,
        .usage       = static_cast<EImageUsage::T>(EImageUsage::ColorAttachment | EImageUsage::Sampled),
    });
    ASSERT_NE(image, nullptr);
    std::shared_ptr<IImageView> view = factory->createImageView(image, ImageViewCreateInfo{});
    ASSERT_NE(view, nullptr);

    const float              positions[]  = {-0.8f, -0.8f, 0.8f, -0.8f, 0.0f, 0.8f};
    std::shared_ptr<IBuffer> vertexBuffer = factory->createBuffer(BufferCreateInfo{
        .label       = "GLSinkFrameUBOVertices",
        .usage       = EBufferUsage::VertexBuffer,
        .size        = sizeof(positions),
        .memoryUsage = EMemoryUsage::CpuToGpu,
    });
    ASSERT_NE(vertexBuffer, nullptr);
    ASSERT_TRUE(vertexBuffer->writeData(positions, sizeof(positions), 0));

    constexpr uint32_t       kTintBytes = 16;
    std::shared_ptr<IBuffer> tintBuffer = factory->createBuffer(BufferCreateInfo{
        .label       = "GLSinkFrameTint",
        .usage       = EBufferUsage::UniformBuffer,
        .size        = kTintBytes,
        .memoryUsage = EMemoryUsage::CpuToGpu,
    });
    ASSERT_NE(tintBuffer, nullptr);
    const float firstTint[4] = {0.0f, 1.0f, 0.0f, 1.0f};
    ASSERT_TRUE(tintBuffer->writeData(firstTint, sizeof(firstTint), 0));

    // The declaration and the GLSL agree on ONE thing: the name. Everything else (which
    // binding point, which texture unit) the backend assigns when the program links.
    const DescriptorSetLayoutDesc tintSetDesc{
        .label    = "GLSinkFrameTintSet",
        .bindings = {DescriptorSetLayoutBinding{
            .binding         = 0,
            .descriptorType  = EPipelineDescriptorType::UniformBuffer,
            .descriptorCount = 1,
            .stageFlags      = EShaderStage::Fragment,
            .name            = "ColorBlock",
        }},
    };
    std::shared_ptr<IDescriptorSetLayout> tintSetLayout = IDescriptorSetLayout::create(render.get(), tintSetDesc);
    ASSERT_NE(tintSetLayout, nullptr);
    std::shared_ptr<IPipelineLayout> tintPipelineLayout =
        IPipelineLayout::create(render.get(), "GLSinkFrameTintLayout", {}, {tintSetLayout});
    ASSERT_NE(tintPipelineLayout, nullptr);

    GraphicsPipelineCreateInfo pipelineCI{};
    pipelineCI.primitiveType               = EPrimitiveType::TriangleList;
    pipelineCI.rasterizationState.cullMode = ECullMode::None;
    pipelineCI.pipelineLayout              = tintPipelineLayout.get();
    pipelineCI.shaderDesc.vertexAttributes = {
        VertexAttribute{.bufferSlot = 0, .location = 0, .format = EVertexAttributeFormat::Float32x2, .offset = 0},
    };
    pipelineCI.shaderDesc.vertexBufferDescs = {
        VertexBufferDescription{.slot = 0, .pitch = 2 * sizeof(float), .inputRate = EVertexInputRate::Vertex},
    };
    const GLProgramSource tintedSource{
        .label        = "GLSinkFrameTinted",
        .vertexGLSL   = kVertexGLSL,
        .fragmentGLSL = kTintedFragmentGLSL,
    };
    std::shared_ptr<GLGraphicsPipeline> pipeline =
        GLGraphicsPipeline::createFromSource(render.get(), tintedSource, pipelineCI);
    ASSERT_NE(pipeline, nullptr) << "a program whose block the backend can point is buildable";
    ASSERT_EQ(pipeline->bufferBindings().size(), 1u) << "the layout declares exactly one uniform block";
    EXPECT_EQ(pipeline->bufferBindings().front().point, 0u) << "the first (only) block gets point 0";
    EXPECT_EQ(pipeline->bufferBindings().front().name, "ColorBlock");

    std::shared_ptr<IDescriptorPool> pool = IDescriptorPool::create(render.get(), DescriptorPoolCreateInfo{});
    ASSERT_NE(pool, nullptr);
    const DescriptorSetHandle tintSet = pool->allocateDescriptorSets(tintSetLayout);
    ASSERT_NE(tintSet.ptr, nullptr);

    IDescriptorSetHelper* helper = render->getDescriptorHelper();
    ASSERT_NE(helper, nullptr) << "the device must answer with the table its sink binds through";
    helper->updateDescriptorSets({IDescriptorSetHelper::genBufferWrite(
        tintSet, 0, 0, EPipelineDescriptorType::UniformBuffer,
        {DescriptorBufferInfo{tintBuffer->getHandle(), 0, kTintBytes}})});

    const auto drawAndReadBack = [&](const char* what)
    {
        std::vector<std::shared_ptr<CommandBuffer>> buffers;
        render->allocateCommandBuffers(1, buffers);
        EXPECT_EQ(buffers.size(), 1u);
        CommandBuffer& cmd = *buffers.front();

        render->beginRecordedFrame();
        EXPECT_TRUE(cmd.begin());

        RenderingInfo rendering;
        rendering.attachments.renderArea = Rect2D{.pos = glm::vec2(0.0f), .extent = glm::vec2(kSize, kSize)};
        rendering.attachments.colors.push_back(RenderAttachment{
            .image      = image.get(),
            .imageView  = view.get(),
            .loadOp     = EAttachmentLoadOp::Clear,
            .storeOp    = EAttachmentStoreOp::Store,
            .clearValue = ClearValue(0.1f, 0.2f, 0.3f, 1.0f),
        });

        cmd.beginRendering(rendering);
        cmd.setViewport(0.0f, 0.0f, static_cast<float>(kSize), static_cast<float>(kSize), 0.0f, 1.0f);
        cmd.bindPipeline(pipeline.get());
        cmd.bindVertexBuffer(0, vertexBuffer.get(), 0);
        cmd.bindDescriptorSets(tintPipelineLayout.get(), 0, {tintSet});
        cmd.draw(3, 1, 0, 0);
        cmd.endRendering(rendering);
        EXPECT_TRUE(cmd.end()) << what;
        render->waitIdle();
        return readTextureRGBA(*image, kSize);
    };

    const auto centreOf = [](const std::vector<unsigned char>& pixels)
    {
        const std::size_t index = (static_cast<std::size_t>(kSize / 2) * kSize + kSize / 2) * 4;
        return std::array<int, 4>{pixels[index], pixels[index + 1], pixels[index + 2], pixels[index + 3]};
    };

    // Two frames, one framebuffer: a pass borrows the device's cached one instead of
    // building an FBO per pass.
    const uint64_t framebuffersBefore = GLFrameBuffer::createdCount();

    const std::vector<unsigned char> tintedFrame  = drawAndReadBack("the tinted frame");
    const std::array<int, 4>         tintedCentre = centreOf(tintedFrame);
    EXPECT_EQ(tintedCentre[0], 0) << "the block's red";
    EXPECT_EQ(tintedCentre[1], 255) << "the block's green -- 255 means the bound UBO reached the shader";
    EXPECT_EQ(tintedCentre[2], 0) << "the block's blue";
    EXPECT_EQ(tintedCentre[3], 255) << "the block's alpha";

    // The same frame with different buffer contents: nothing else is re-created, so a
    // colour that follows the buffer is the descriptor binding, not the pipeline.
    const float secondTint[4] = {0.0f, 0.0f, 1.0f, 1.0f};
    ASSERT_TRUE(tintBuffer->writeData(secondTint, sizeof(secondTint), 0));
    const std::vector<unsigned char> updatedFrame  = drawAndReadBack("the frame after the UBO update");
    const std::array<int, 4>         updatedCentre = centreOf(updatedFrame);
    EXPECT_EQ(updatedCentre[0], 0);
    EXPECT_EQ(updatedCentre[1], 0);
    EXPECT_EQ(updatedCentre[2], 255) << "the UBO update must reach the shader through the same binding";
    EXPECT_EQ(updatedCentre[3], 255);
    EXPECT_NE(tintedFrame, updatedFrame) << "an unreadable UBO would answer the same colour twice";
    EXPECT_EQ(GLFrameBuffer::createdCount(), framebuffersBefore + 1)
        << "the second frame's pass must reuse the first frame's framebuffer";

    // The deterministic shape of the frame is unchanged: clear colour outside, one colour
    // inside, exactly two distinct colours, and the corners are the clear colour.
    const auto pixelAt = [](const std::vector<unsigned char>& pixels, uint32_t x, uint32_t y)
    {
        const std::size_t index = (static_cast<std::size_t>(y) * kSize + x) * 4;
        return std::array<int, 4>{pixels[index], pixels[index + 1], pixels[index + 2], pixels[index + 3]};
    };
    std::set<std::array<int, 3>> distinctColors;
    std::size_t                  tintedPixels = 0;
    for (uint32_t y = 0; y < kSize; ++y) {
        for (uint32_t x = 0; x < kSize; ++x) {
            const std::array<int, 4> texel = pixelAt(updatedFrame, x, y);
            distinctColors.insert(std::array<int, 3>{texel[0], texel[1], texel[2]});
            if (texel[0] == 0 && texel[1] == 0 && texel[2] == 255) {
                ++tintedPixels;
            }
        }
    }
    const std::array<int, 4> corner = pixelAt(updatedFrame, 2, 2);
    EXPECT_EQ(corner[0], 26) << "clear red";
    EXPECT_EQ(corner[1], 51) << "clear green";
    EXPECT_EQ(corner[2], 77) << "clear blue";
    EXPECT_EQ(distinctColors.size(), 2u) << "clear plus tint is the whole frame";
    EXPECT_NEAR(static_cast<double>(tintedPixels) / (static_cast<double>(kSize) * kSize), 0.32, 0.005)
        << "the tinted triangle covers the same analytic area as the smoke test";

    render->destroy();
}

/// The framebuffer cache: a pass with the same attachments must land on the same GL
/// framebuffer, a destroyed attachment must not stay cached, and every name the device
/// created must be deleted with it.
TEST(GLSinkFrame, FrameBufferCacheReusesInvalidatesAndDoesNotLeak)
{
    SDLNativeWindow window;
    ASSERT_TRUE(createGLWindow(window, "GLSinkFrameCacheTest"));

    RenderCreateInfo ci;
    ci.renderAPI = ERenderAPI::OpenGL;
    ci.startupSurfaces.push_back(StartupSurfaceDesc{
        .surface     = &window,
        .swapchainCI = SwapchainCreateInfo{.bVsync = false},
    });

    std::unique_ptr<IRender> render{IRender::create(ci)};
    ASSERT_NE(render, nullptr);
    ASSERT_TRUE(render->init(ci));
    ASSERT_TRUE(ya::test::loadGLEntryPoints());

    auto* glRender = dynamic_cast<GLRender*>(render.get());
    ASSERT_NE(glRender, nullptr);
    GLFrameBufferCache& cache = glRender->frameBufferCache();

    IRenderResourceFactory* factory = render->getResourceFactory();
    ASSERT_NE(factory, nullptr);
    const auto makeTarget = [factory](const char* label)
    {
        return factory->createImage(ImageCreateInfo{
            .label       = label,
            .format      = EFormat::R8G8B8A8_UNORM,
            .extent      = {.width = 64, .height = 64, .depth = 1},
            .mipLevels   = 1,
            .arrayLayers = 1,
            .usage       = static_cast<EImageUsage::T>(EImageUsage::ColorAttachment | EImageUsage::Sampled),
        });
    };
    // Exactly what the sink builds for a colour-only pass.
    const auto passDescription = [](const std::shared_ptr<IImage>& target)
    {
        FrameBufferCreateInfo info;
        info.label  = "GLSinkFrameCachePass";
        info.width  = 64;
        info.height = 64;
        info.colorImages.push_back(target);
        return info;
    };
    const auto nameOf = [](GLFrameBuffer* framebuffer)
    { return static_cast<GLuint>(reinterpret_cast<uintptr_t>(framebuffer->getHandle())); };

    std::shared_ptr<IImage> first = makeTarget("GLSinkFrameCacheTarget0");
    ASSERT_NE(first, nullptr);
    const uint64_t createdBefore = GLFrameBuffer::createdCount();
    const uint64_t deletedBefore = GLFrameBuffer::deletedCount();

    GLFrameBuffer* cached = cache.acquire(passDescription(first));
    ASSERT_NE(cached, nullptr);
    const GLuint cachedName = nameOf(cached);
    ASSERT_NE(cachedName, 0u);
    ASSERT_TRUE(cached->begin(nullptr));
    GLint bound = 0;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &bound);
    EXPECT_EQ(static_cast<GLuint>(bound), cachedName) << "begin() must bind the cached framebuffer itself";
    EXPECT_TRUE(cached->end(nullptr));

    // The same attachments again: the same object and the same GL name, with no new name
    // created -- that is what "a pass costs no framebuffer" means.
    GLFrameBuffer* reused = cache.acquire(passDescription(first));
    EXPECT_EQ(reused, cached) << "a second pass with the same attachments must reuse the framebuffer";
    EXPECT_EQ(nameOf(reused), cachedName);
    EXPECT_EQ(GLFrameBuffer::createdCount(), createdBefore + 1) << "one framebuffer for any number of passes";

    // A different target is a different entry.
    std::shared_ptr<IImage> other = makeTarget("GLSinkFrameCacheTarget1");
    ASSERT_NE(other, nullptr);
    GLFrameBuffer* otherFrame = cache.acquire(passDescription(other));
    ASSERT_NE(otherFrame, nullptr);
    EXPECT_NE(otherFrame, cached);
    const GLuint otherName = nameOf(otherFrame);
    EXPECT_NE(otherName, cachedName);
    EXPECT_EQ(cache.size(), 2u);

    // Destroy the second target: its entry must go, not linger over a name that no longer
    // names that texture.
    other.reset();
    cache.purge();
    EXPECT_EQ(cache.size(), 1u) << "a destroyed attachment must invalidate its entry";
    while (glGetError() != GL_NO_ERROR) {
        // Anything already pending belongs to an earlier call, not to the invalidation.
    }
    std::shared_ptr<IImage> replacement = makeTarget("GLSinkFrameCacheTarget2");
    ASSERT_NE(replacement, nullptr);
    GLFrameBuffer* rebuilt = cache.acquire(passDescription(replacement));
    ASSERT_NE(rebuilt, nullptr);
    // A fresh entry, not the invalidated one. Neither the GL name nor the object address is
    // evidence here -- the driver recycles names and the allocator recycles the object -- so
    // the create count is what proves a new framebuffer was built for a new attachment.
    EXPECT_NE(rebuilt, cached) << "the live entry is not the one that was just rebuilt";
    EXPECT_EQ(GLFrameBuffer::createdCount(), createdBefore + 3) << "three attachment sets, three framebuffers";
    EXPECT_EQ(glGetError(), GL_NO_ERROR) << "invalidation must not leave a GL error behind";

    // Every name created inside this test must be deleted when the device goes: the cache
    // owns them, so its destruction is where the count has to balance.
    render->destroy();
    EXPECT_EQ(GLFrameBuffer::deletedCount() - deletedBefore, GLFrameBuffer::createdCount() - createdBefore)
        << "the framebuffer names must not outlive the device";

    render->destroy();
}


/// The capability bits are read from the context that was created, and the format answers
/// from the one table the image path uses. The version string is printed because "GL 4.1
/// has no SSBO" is a claim about THIS context, not about the platform.
TEST(GLSinkFrame, CapabilitiesFollowTheContextVersion)
{
    SDLNativeWindow window;
    ASSERT_TRUE(createGLWindow(window, "GLSinkFrameCapabilities"));

    RenderCreateInfo ci;
    ci.renderAPI = ERenderAPI::OpenGL;
    ci.startupSurfaces.push_back(StartupSurfaceDesc{
        .surface     = &window,
        .swapchainCI = SwapchainCreateInfo{.bVsync = false},
    });
    std::unique_ptr<IRender> render{IRender::create(ci)};
    ASSERT_NE(render, nullptr);
    ASSERT_TRUE(render->init(ci));
    ASSERT_TRUE(ya::test::loadGLEntryPoints());

    auto* glRender = dynamic_cast<GLRender*>(render.get());
    ASSERT_NE(glRender, nullptr);
    const RenderDeviceInfo info = render->getDeviceInfo();
    std::printf("GLSinkFrame: capability evidence: GL_VERSION='%s' glslVersion=%u esContext=%d\n",
                info.apiVersion.c_str(), glRender->glslVersion(), glRender->context().isEsContext() ? 1 : 0);

    // Apple's ceiling is 4.1, which is the floor this test needs to say anything about
    // compute and storage buffers.
    EXPECT_EQ(glRender->context().versionMajor(), 4u) << info.apiVersion;
    EXPECT_EQ(glRender->context().versionMinor(), 1u) << info.apiVersion;
    EXPECT_EQ(glRender->glslVersion(), 410u) << "the #version line a source has to carry";
    EXPECT_FALSE(glRender->context().isEsContext());

    const RenderCapabilities& caps = render->getCapabilities();
    EXPECT_FALSE(caps.computeShader) << "GL 4.1 has no compute stage";
    EXPECT_FALSE(caps.storageBuffer) << "shader storage buffers are GL 4.3";
    EXPECT_TRUE(caps.geometryShader) << "geometry shaders are GL 3.2";
    EXPECT_TRUE(caps.baseVertexDraw) << "glDrawElementsBaseVertex is GL 3.2";
    EXPECT_TRUE(caps.dynamicCullMode);
    EXPECT_FALSE(caps.meshShader);
    EXPECT_FALSE(caps.taskShader);
    // Indirect draws are refused by the sink until they are implemented: the bit answers
    // what can be recorded, so it must not claim one the replay would refuse.
    EXPECT_FALSE(caps.drawIndirect);
    EXPECT_FALSE(caps.drawIndexedIndirect);

    // Format answers come from the same table the image path uses; a format it cannot name
    // is refused rather than substituted.
    EXPECT_TRUE(render->queryTextureFormatSupport(EFormat::R8G8B8A8_UNORM).sampled);
    EXPECT_TRUE(render->isTextureFormatSupported(EFormat::R8G8B8A8_UNORM, EImageUsage::TransferDst));
    EXPECT_TRUE(render->supportsMipGeneration(EFormat::R8G8B8A8_UNORM));
    EXPECT_FALSE(render->supportsMipGeneration(EFormat::D32_SFLOAT)) << "a depth target has no filtered reduction";
    EXPECT_GT(render->getUniformBufferOffsetAlignment(), 0u);

    render->destroy();
}

/// The swapchain is a live view of the surface's drawable, so a resize changes the extent
/// without a rebuilt object -- and the frame the same recording produces must not change.
/// This is the case a per-pass or per-resize object cache gets wrong.
TEST(GLSinkFrame, SurfaceResizeKeepsTheFrameAndFollowsTheDrawable)
{
    SDLNativeWindow window;
    ASSERT_TRUE(createGLWindow(window, "GLSinkFrameResize"));

    RenderCreateInfo ci;
    ci.renderAPI = ERenderAPI::OpenGL;
    ci.startupSurfaces.push_back(StartupSurfaceDesc{
        .surface     = &window,
        .swapchainCI = SwapchainCreateInfo{.bVsync = false},
    });
    std::unique_ptr<IRender> render{IRender::create(ci)};
    ASSERT_NE(render, nullptr);
    ASSERT_TRUE(render->init(ci));
    ASSERT_TRUE(ya::test::loadGLEntryPoints());

    const SurfaceId        id      = render->findSurfaceId(window);
    IRenderSurfaceContext* surface = render->findSurface(id);
    ASSERT_NE(surface, nullptr);
    ASSERT_NE(surface->getSwapchain(), nullptr);

    int width  = 0;
    int height = 0;
    window.getDrawableSize(width, height);
    const Extent2D before = surface->getSwapchain()->getExtent();
    EXPECT_EQ(before.width, static_cast<uint32_t>(std::max(width, 0)));
    EXPECT_EQ(before.height, static_cast<uint32_t>(std::max(height, 0)));

    FSmokeFrame frame;
    ASSERT_TRUE(FSmokeFrame::build(*render, *render->getResourceFactory(), "GLSinkFrameResizeTarget", frame));
    const ClearValue                  clear(0.1f, 0.2f, 0.3f, 1.0f);
    const std::vector<unsigned char> before_frame = frame.draw(*render, clear);
    expectSmokeFrame(before_frame, "before the resize");

    // Present once through the surface, then resize the window and present again: a
    // recreate is what a real window does, and the swapchain must follow it.
    int32_t imageIndex = -1;
    ASSERT_TRUE(surface->begin(&imageIndex));
    ASSERT_EQ(imageIndex, 0);
    // A frame that recorded nothing still has to legalize the image it acquired. GL has no
    // layout to transition, so the recording is empty -- but it is this surface's own
    // recording, not a device-wide singleton the present path borrows.
    ASSERT_NE(surface->presentFallbackCommand(static_cast<uint32_t>(imageIndex)), nullptr);
    ASSERT_TRUE(surface->present(imageIndex).isPresented());

    ASSERT_TRUE(window.setWindowSize(420, 320));
    surface->requestRecreate();
    imageIndex = -1;
    ASSERT_TRUE(surface->begin(&imageIndex));
    EXPECT_EQ(imageIndex, 0) << "a presentable resized surface still acquires";
    ASSERT_TRUE(surface->present(imageIndex).isPresented());

    window.getDrawableSize(width, height);
    const Extent2D after = surface->getSwapchain()->getExtent();
    EXPECT_EQ(after.width, static_cast<uint32_t>(std::max(width, 0)));
    EXPECT_EQ(after.height, static_cast<uint32_t>(std::max(height, 0)));
    EXPECT_NE(after.width, before.width) << "the swapchain must follow the resized drawable";

    const std::vector<unsigned char> afterFrame = frame.draw(*render, clear);
    EXPECT_EQ(afterFrame, before_frame) << "a resize must not change the frame the same recording produces";
    expectSmokeFrame(afterFrame, "after the resize");

    render->waitIdle();
    render->destroy();
}

/// The documented teardown order is surface -> swapchain -> device, and it is the order
/// that hid a use-after-destroy in the descriptor pool. Walking it explicitly is what keeps
/// the next owner from discovering it as a crash.
TEST(GLSinkFrame, SurfaceContextDiesBeforeItsDevice)
{
    SDLNativeWindow window;
    ASSERT_TRUE(createGLWindow(window, "GLSinkFrameTeardown"));

    RenderCreateInfo ci;
    ci.renderAPI = ERenderAPI::OpenGL;
    ci.startupSurfaces.push_back(StartupSurfaceDesc{
        .surface     = &window,
        .swapchainCI = SwapchainCreateInfo{.bVsync = false},
    });
    std::unique_ptr<IRender> render{IRender::create(ci)};
    ASSERT_NE(render, nullptr);
    ASSERT_TRUE(render->init(ci));
    ASSERT_TRUE(ya::test::loadGLEntryPoints());

    const SurfaceId id = render->findSurfaceId(window);
    ASSERT_TRUE(id.valid());
    IRenderSurfaceContext* surface = render->findSurface(id);
    ASSERT_NE(surface, nullptr);

    // The surface owns the swapchain: releasing the surface first is the order a window
    // close takes, and the device must survive it.
    EXPECT_TRUE(render->destroySurfaceContext(id));
    EXPECT_EQ(render->findSurface(id), nullptr);
    EXPECT_FALSE(render->destroySurfaceContext(id)) << "releasing the same surface twice is a caller error, not a crash";

    // A frame with no surface left still retires and tears down cleanly.
    render->beginRecordedFrame();
    render->waitIdle();
    while (glGetError() != GL_NO_ERROR) {
        // Anything already pending belongs to an earlier call.
    }
    render->destroy();
    EXPECT_EQ(glGetError(), GL_NO_ERROR) << "surface -> swapchain -> device must leave no GL error";
}


#endif // YA_HAVE_GL_BACKEND

} // namespace ya
