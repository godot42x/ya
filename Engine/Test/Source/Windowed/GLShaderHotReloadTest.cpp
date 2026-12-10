#include "RHI/Core/CommandBuffer.h"
#include "RHI/Core/Pipeline.h"
#include "RHI/Core/RenderPass.h"
#include "RHI/NativeWindow.h"
#include "RHI/Render.h"
#include "RHI/Shader.h"
#include "RHI/ShaderSlang/Processor.h"
#include "RHI/Shader/ShaderHotReload.h"

#include <gtest/gtest.h>

#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <system_error>
#include <thread>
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

using Pixel = std::array<int, 4>;

constexpr Pixel kClear{26, 51, 77, 255};
constexpr Pixel kOrangePixel{255, 64, 0, 255};
constexpr Pixel kBluePixel{51, 102, 204, 255};

const char* kOrange = "float4(1.0, 0.25, 0.0, 1.0)";
const char* kBlue   = "float4(0.2, 0.4, 0.8, 1.0)";

/// The triangle the other GL suites draw, with the fragment stage's colour left as text so an edit
/// is one literal. The geometry has to stay put, or the pixels would move for a reason that is not
/// the reload.
std::string triangleModule(const std::string& colour)
{
    return "struct VSOutput\n"
           "{\n"
           "    float4 position : SV_Position;\n"
           "};\n"
           "\n"
           "[shader(\"vertex\")]\n"
           "VSOutput vertMain(uint vertexId : SV_VertexID)\n"
           "{\n"
           "    float2 corner = vertexId == 0 ? float2(-0.8, -0.8) : (vertexId == 1 ? float2(0.8, -0.8) : float2(0.0, 0.8));\n"
           "    VSOutput output;\n"
           "    output.position = float4(corner, 0.0, 1.0);\n"
           "    return output;\n"
           "}\n"
           "\n"
           "[shader(\"fragment\")]\n"
           "float4 fragMain(VSOutput input) : SV_Target\n"
           "{\n"
           "    return " +
           colour +
           ";\n"
           "}\n";
}

/// An edit the compatible-pipeline target cannot express: the module is valid Slang, but it reads
/// an SSBO, which the GL target refuses by name rather than linking something that draws nothing.
const char* kStorageBufferModule = R"(RWStructuredBuffer<float> tint;

struct VSOutput
{
    float4 position : SV_Position;
};

[shader("vertex")]
VSOutput vertMain(uint vertexId : SV_VertexID)
{
    float2 corner = vertexId == 0 ? float2(-0.8, -0.8) : (vertexId == 1 ? float2(0.8, -0.8) : float2(0.0, 0.8));
    VSOutput output;
    output.position = float4(corner, 0.0, 1.0);
    return output;
}

[shader("fragment")]
float4 fragMain(VSOutput input) : SV_Target
{
    return float4(tint[0], 0.0, 0.0, 1.0);
}
)";

/// A module whose colour arrives through a push constant: the only thing a rebuild can break at link
/// time is the layout that has to carry the member, so it is what a refused rebuild is made of.
const char* kPushTriangleModule = R"(struct PushValues
{
    float4 tint;
};

[[vk::push_constant]] PushValues pc;

struct VSOutput
{
    float4 position : SV_Position;
};

[shader("vertex")]
VSOutput vertMain(uint vertexId : SV_VertexID)
{
    float2 corner = vertexId == 0 ? float2(-0.8, -0.8) : (vertexId == 1 ? float2(0.8, -0.8) : float2(0.0, 0.8));
    VSOutput output;
    output.position = float4(corner, 0.0, 1.0);
    return output;
}

[shader("fragment")]
float4 fragMain(VSOutput input) : SV_Target
{
    return pc.tint;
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

/// An edited shader file reaches the screen. The files live in a temporary directory, not in the
/// shader tree: the point is that the service watches a directory it is given, and a test that
/// edited the engine's own shaders would be a test that changes what it tests.
class GLShaderHotReloadTest : public ::testing::Test
{
  protected:
    void SetUp() override
    {
        ASSERT_TRUE(createGLWindow(_window, "GLShaderHotReloadTest"));

        std::error_code error;
        _root = std::filesystem::temp_directory_path(error) / "ya-gl-shader-hot-reload";
        ASSERT_FALSE(error) << error.message();
        std::filesystem::remove_all(_root, error);
        std::filesystem::create_directories(_root / "cache", error);
        ASSERT_FALSE(error) << error.message();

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
        ASSERT_EQ(_gl->glslDialect(), gl::EGlslDialect::Desktop) << "this test describes a desktop core context";

        IRenderResourceFactory* factory = _render->getResourceFactory();
        ASSERT_NE(factory, nullptr);
        _image = factory->createImage(ImageCreateInfo{
            .label       = "GLShaderHotReloadTarget",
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
        // The service goes first: it detaches itself from the storage and from the watcher, both of
        // which outlive it in other suites.
        _hotReload.reset();
        if (_render != nullptr) {
            _render->destroy();
            _render.reset();
        }
        _window.destroy();
        std::error_code error;
        std::filesystem::remove_all(_root, error);
    }

    void writeModule(const std::string& name, const std::string& colour)
    {
        std::ofstream file(_root / name, std::ios::binary | std::ios::trunc);
        ASSERT_TRUE(file.good()) << name;
        file << triangleModule(colour);
        file.close();
        ASSERT_FALSE(file.fail()) << name;
    }

    void writeText(const std::string& name, const std::string& text)
    {
        std::ofstream file(_root / name, std::ios::binary | std::ios::trunc);
        ASSERT_TRUE(file.good()) << name;
        file << text;
        file.close();
        ASSERT_FALSE(file.fail()) << name;
    }

    /// The watcher scans a directory when it is asked to watch it, so the files have to exist by the
    /// time this runs -- which is also how a host starts: shaders are on disk before the first frame.
    void startWatching()
    {
        _hotReload = std::make_shared<ShaderHotReload>(_storage, _root.generic_string());
    }

    /// One frame of hot-reload work per attempt, until the file's change has been seen. The mtime
    /// the watcher compares has millisecond resolution, and the writes in this suite are close
    /// together, so the ones that follow an earlier write are given a moment to land in a later one.
    bool waitForReload(uint64_t expected)
    {
        for (int attempt = 0; attempt < 400; ++attempt) {
            _hotReload->poll();
            if (_hotReload->reloadCount() >= expected) {
                return true;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        return false;
    }

    static void settle() { std::this_thread::sleep_for(std::chrono::milliseconds(25)); }

    std::shared_ptr<GLGraphicsPipeline> createPipeline(const std::string& module)
    {
        GraphicsPipelineCreateInfo ci{};
        ci.primitiveType               = EPrimitiveType::TriangleList;
        ci.rasterizationState.cullMode = ECullMode::None;
        ci.shaderDesc.shaderName       = module;

        gl::FProgramFailure                 failure;
        std::shared_ptr<GLGraphicsPipeline> pipeline = GLGraphicsPipeline::createFromDesc(_render.get(), ci, &failure);
        EXPECT_NE(pipeline, nullptr) << "GL program '" << failure.label << "': "
                                     << gl::programFailureName(failure.code) << " -- " << failure.detail;
        return pipeline;
    }

    /// One recorded frame through the RHI, read back. The stages call beginFrame() before they
    /// record, and so does this: that is the hook a lazily rebuilt program appears on.
    std::vector<unsigned char> drawFrame(IGraphicsPipeline& pipeline) { return drawFrameImpl(pipeline, nullptr, nullptr, 0); }

    /// The same frame with push constants written after the pipeline is bound, which is the order the
    /// sink requires: the program it writes into is the bound one.
    std::vector<unsigned char> drawFrameWithPush(IGraphicsPipeline&   pipeline,
                                                 IPipelineLayout&     layout,
                                                 const void*          data,
                                                 uint32_t             size)
    {
        return drawFrameImpl(pipeline, &layout, data, size);
    }

    std::vector<unsigned char> drawFrameImpl(IGraphicsPipeline& pipeline,
                                             IPipelineLayout*   pushLayout,
                                             const void*        pushData,
                                             uint32_t           pushSize)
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
            .image      = _image.get(),
            .imageView  = _view.get(),
            .loadOp     = EAttachmentLoadOp::Clear,
            .storeOp    = EAttachmentStoreOp::Store,
            .clearValue = ClearValue(26.0f / 255.0f, 51.0f / 255.0f, 77.0f / 255.0f, 1.0f),
        });
        command.beginRendering(rendering);
        command.setViewport(0.0f, 0.0f, static_cast<float>(kSize), static_cast<float>(kSize), 0.0f, 1.0f);
        command.bindPipeline(&pipeline);
        if (pushLayout != nullptr) {
            command.pushConstants(pushLayout, EShaderStage::Vertex | EShaderStage::Fragment, 0, pushSize, pushData);
        }
        command.draw(3, 1, 0, 0);
        command.endRendering(rendering);
        if (!command.end()) {
            return {};
        }
        _render->waitIdle();
        return readTextureRGBA(*_image, kSize);
    }

    static Pixel centreOf(const std::vector<unsigned char>& pixels)
    {
        const std::size_t at = (static_cast<std::size_t>(kSize / 2) * kSize + kSize / 2) * 4;
        return Pixel{pixels[at], pixels[at + 1], pixels[at + 2], pixels[at + 3]};
    }

    std::filesystem::path            _root;
    SDLNativeWindow                  _window;
    std::unique_ptr<IRender>         _render;
    GLRender*                        _gl = nullptr;
    std::shared_ptr<ShaderStorage>   _storage;
    std::shared_ptr<ShaderHotReload> _hotReload;
    std::shared_ptr<IImage>          _image;
    std::shared_ptr<IImageView>      _view;
};

/// Teardown order: after shutdown, an edit that lands later must not reach the storage. A recompile
/// against a destroyed device is an abort, not a stale frame -- the host stops the service before
/// it stops the device (see RenderRuntime::shutdown).
TEST_F(GLShaderHotReloadTest, ShutdownStopsReloading)
{
    writeModule("Triangle.slang", kOrange);
    startWatching();
    std::shared_ptr<GLGraphicsPipeline> pipeline = createPipeline("Triangle.slang");
    ASSERT_NE(pipeline, nullptr);
    ASSERT_EQ(_hotReload->trackedCount(), 1u);

    _hotReload->shutdown();
    EXPECT_EQ(_hotReload->trackedCount(), 0u) << "the tracks go with the shutdown";

    settle();
    writeModule("Triangle.slang", kBlue);
    settle();
    _hotReload->poll();
    EXPECT_EQ(_hotReload->reloadCount(), 0u) << "a shut-down service must not recompile";
}

/// Acceptance: the frame is drawn from a file, the file is edited, and the next frame is drawn from
/// the edit -- on the same pipeline object, because that is what a stage holds.
TEST_F(GLShaderHotReloadTest, RedrawsTheFrameWhenItsModuleIsEdited)

{
    writeModule("Triangle.slang", kOrange);
    startWatching();
    std::shared_ptr<GLGraphicsPipeline> pipeline = createPipeline("Triangle.slang");
    ASSERT_NE(pipeline, nullptr);
    EXPECT_EQ(_hotReload->trackedCount(), 1u) << "loading the description is what registers it";
    EXPECT_EQ(_hotReload->reloadCount(), 0u);

    const std::vector<unsigned char> before = drawFrame(*pipeline);
    ASSERT_EQ(before.size(), static_cast<std::size_t>(kSize) * kSize * 4);
    EXPECT_EQ(centreOf(before), kOrangePixel) << "the module on disk, before the edit";
    const std::string keyBefore    = pipeline->programKey();
    void* const       handleBefore = pipeline->getHandle();

    settle();
    writeModule("Triangle.slang", kBlue);
    ASSERT_TRUE(waitForReload(1)) << "the watcher never saw the edit";
    EXPECT_EQ(_hotReload->reloadCount(), 1u);

    const std::vector<unsigned char> after = drawFrame(*pipeline);
    ASSERT_EQ(after.size(), static_cast<std::size_t>(kSize) * kSize * 4);
    EXPECT_EQ(centreOf(after), kBluePixel) << "the same pipeline draws the edited module";
    EXPECT_NE(centreOf(before), centreOf(after)) << "the edit has to move the pixel, not the frame";
    EXPECT_NE(pipeline->programKey(), keyBefore) << "a program built from different SPIR-V is a different program";
    EXPECT_NE(pipeline->getHandle(), handleBefore) << "and it is a different GL program";
}

/// A program is not rebuilt because some other description recompiled, and not at all while its own
/// file is untouched. The key is the whole claim: a rebuild would change it.
TEST_F(GLShaderHotReloadTest, LeavesTheProgramAloneWhileItsOwnFileIsUntouched)
{
    writeModule("First.slang", kOrange);
    writeModule("Second.slang", kOrange);
    startWatching();
    std::shared_ptr<GLGraphicsPipeline> first  = createPipeline("First.slang");
    std::shared_ptr<GLGraphicsPipeline> second = createPipeline("Second.slang");
    ASSERT_NE(first, nullptr);
    ASSERT_NE(second, nullptr);
    ASSERT_EQ(_hotReload->trackedCount(), 2u);

    const std::vector<unsigned char> firstPixels = drawFrame(*first);
    ASSERT_EQ(firstPixels.size(), static_cast<std::size_t>(kSize) * kSize * 4);
    EXPECT_EQ(centreOf(firstPixels), kOrangePixel);
    const std::string firstKey    = first->programKey();
    void* const       firstHandle = first->getHandle();
    const std::string secondKey   = second->programKey();

    settle();
    writeModule("Second.slang", kBlue);
    ASSERT_TRUE(waitForReload(1));

    const std::vector<unsigned char> afterFirst = drawFrame(*first);
    ASSERT_EQ(afterFirst.size(), static_cast<std::size_t>(kSize) * kSize * 4);
    EXPECT_EQ(first->programKey(), firstKey) << "another description's edit is not this program's change";
    EXPECT_EQ(first->getHandle(), firstHandle);
    EXPECT_EQ(centreOf(afterFirst), kOrangePixel) << "the untouched module still draws what it did";

    const std::vector<unsigned char> afterSecond = drawFrame(*second);
    ASSERT_EQ(afterSecond.size(), static_cast<std::size_t>(kSize) * kSize * 4);
    EXPECT_EQ(centreOf(afterSecond), kBluePixel) << "the edited module is the one that changes";
    EXPECT_NE(second->programKey(), secondKey);
    const std::string secondKeyAfter = second->programKey();

    // And with nothing edited at all, no module is recompiled -- and a program is only rebuilt when
    // its description's module key changes, so a storage that did not move cannot have rebuilt one.
    const uint64_t reloads    = _hotReload->reloadCount();
    const uint64_t generation = _storage->generation();
    for (int frame = 0; frame < 4; ++frame) {
        drawFrame(*first);
        drawFrame(*second);
    }
    EXPECT_EQ(_hotReload->reloadCount(), reloads) << "no edit, no recompile";
    EXPECT_EQ(_storage->generation(), generation) << "no edit, no module stored";
    EXPECT_EQ(first->programKey(), firstKey);
    EXPECT_EQ(second->programKey(), secondKeyAfter);
}

/// An edit that compiles as Slang but that this target cannot express leaves the last program that
/// did link on screen: the refusal names itself once, and the frame is not blanked by a file the
/// device cannot honour.
TEST_F(GLShaderHotReloadTest, KeepsTheLastGoodProgramWhenTheEditCannotBeExpressed)
{
    writeModule("Triangle.slang", kOrange);
    startWatching();
    std::shared_ptr<GLGraphicsPipeline> pipeline = createPipeline("Triangle.slang");
    ASSERT_NE(pipeline, nullptr);

    const std::vector<unsigned char> before = drawFrame(*pipeline);
    ASSERT_EQ(before.size(), static_cast<std::size_t>(kSize) * kSize * 4);
    EXPECT_EQ(centreOf(before), kOrangePixel);
    const std::string keyBefore    = pipeline->programKey();
    void* const       handleBefore = pipeline->getHandle();
    ASSERT_EQ(pipeline->lastFailure().code, gl::EProgramFailure::None);

    settle();
    writeText("Triangle.slang", kStorageBufferModule);
    ASSERT_TRUE(waitForReload(1)) << "the edit has to reach the storage before the pipeline can judge it";

    // The refusal is a fact in the log as well as a field on the object: one line, carrying the
    // description's key and the verdict, so a reader who was not in the debugger can see why the
    // frame did not change.
    testing::internal::CaptureStdout();
    const std::vector<unsigned char> after  = drawFrame(*pipeline);
    const std::string                logged = testing::internal::GetCapturedStdout();
    ASSERT_EQ(after.size(), static_cast<std::size_t>(kSize) * kSize * 4);
    EXPECT_EQ(pipeline->lastFailure().code, gl::EProgramFailure::RefusedCapability)
        << gl::programFailureName(pipeline->lastFailure().code) << " -- " << pipeline->lastFailure().detail;
    EXPECT_EQ(centreOf(after), kOrangePixel) << "the last program that linked is still the one drawing";
    EXPECT_EQ(pipeline->programKey(), keyBefore) << "a refused edit does not become this program's identity";
    EXPECT_EQ(pipeline->getHandle(), handleBefore);

    const std::string label = "GL program '" + pipeline->programKey() + "'";
    EXPECT_NE(logged.find("GL program '"), std::string::npos) << "a refused edit is logged, not only stored: " << logged;
    EXPECT_NE(logged.find(gl::programFailureName(pipeline->lastFailure().code)), std::string::npos) << logged;
    EXPECT_EQ(logged.find("GL program '"), logged.rfind("GL program '")) << "reported once, not every frame";
}

/// A rebuild that cannot become a program is named and the pipeline stops drawing it: build() fails
/// closed on purpose, because drawing with the previous program against the new descriptor would
/// silently pair an old shader with state it was not built for. What was missing is the name -- the
/// caller saw a pipeline that stopped drawing and no reason anywhere.
TEST_F(GLShaderHotReloadTest, NamesARefusedRebuildInsteadOfGoingQuiet)
{
    writeText("Push.slang", kPushTriangleModule);

    std::shared_ptr<IPipelineLayout> wide = IPipelineLayout::create(
        _render.get(),
        "PushWide",
        {PushConstantRange{.offset = 0, .size = 16, .stageFlags = EShaderStage::Vertex | EShaderStage::Fragment}},
        {});
    ASSERT_NE(wide, nullptr);

    GraphicsPipelineCreateInfo ci{};
    ci.primitiveType               = EPrimitiveType::TriangleList;
    ci.rasterizationState.cullMode = ECullMode::None;
    ci.shaderDesc.shaderName       = "Push.slang";
    ci.pipelineLayout              = wide.get();

    gl::FProgramFailure                 failure;
    std::shared_ptr<GLGraphicsPipeline> pipeline = GLGraphicsPipeline::createFromDesc(_render.get(), ci, &failure);
    ASSERT_NE(pipeline, nullptr) << "GL program '" << failure.label << "': " << gl::programFailureName(failure.code)
                                << " -- " << failure.detail;

    const float                      orange[4] = {1.0f, 0.25f, 0.0f, 1.0f};
    const std::vector<unsigned char> before    = drawFrameWithPush(*pipeline, *wide, orange, sizeof(orange));
    ASSERT_EQ(before.size(), static_cast<std::size_t>(kSize) * kSize * 4);
    EXPECT_EQ(centreOf(before), kOrangePixel) << "the push member reaches the uniform it was resolved to";
    EXPECT_EQ(pipeline->lastFailure().code, gl::EProgramFailure::None);

    // The descriptor now declares a range the module's member does not fit in, so the rebuild cannot
    // resolve it against the layout it is handed.
    std::shared_ptr<IPipelineLayout> narrow = IPipelineLayout::create(
        _render.get(),
        "PushNarrow",
        {PushConstantRange{.offset = 0, .size = 8, .stageFlags = EShaderStage::Vertex | EShaderStage::Fragment}},
        {});
    ASSERT_NE(narrow, nullptr);
    ci.pipelineLayout = narrow.get();
    pipeline->updateDesc(ci);

    testing::internal::CaptureStdout();
    const std::vector<unsigned char> after  = drawFrame(*pipeline);
    const std::string                logged = testing::internal::GetCapturedStdout();
    ASSERT_EQ(after.size(), static_cast<std::size_t>(kSize) * kSize * 4);
    EXPECT_EQ(pipeline->lastFailure().code, gl::EProgramFailure::RefusedCapability) << logged;
    EXPECT_NE(pipeline->lastFailure().detail.find("tint"), std::string::npos)
        << "the reason names the member, not just the pass: " << pipeline->lastFailure().detail;
    EXPECT_EQ(centreOf(after), kClear) << "a failed rebuild fails closed: the frame is the clear value";
    EXPECT_EQ(pipeline->getHandle(), nullptr) << "the program that could not be rebuilt is not left reachable";
    EXPECT_TRUE(pipeline->programKey().empty()) << "a program that does not exist has no identity";
    EXPECT_NE(logged.find("GL program '"), std::string::npos) << "and the caller is told why: " << logged;
}

/// A description loaded for the first time after its file changed compiles the text as it is now.
/// That is what makes an edit that lands before the preload reaches a description harmless: nothing
/// was cached under the description, and the module cache is keyed by the source, not by the name.
/// Two storages over one cache directory model two runs, the second one loading for the first time.
TEST_F(GLShaderHotReloadTest, FirstLoadAfterAnEditCompilesTheNewText)
{
    writeModule("Prefetched.slang", kOrange);

    // The way an earlier run leaves it: the old text compiled and its module cached on disk.
    std::shared_ptr<GLGraphicsPipeline> warm = createPipeline("Prefetched.slang");
    ASSERT_NE(warm, nullptr);
    EXPECT_EQ(centreOf(drawFrame(*warm)), kOrangePixel);

    // The edit lands before anything loads the description again.
    writeModule("Prefetched.slang", kBlue);

    auto freshStorage = std::make_shared<ShaderStorage>(ShaderProcessorFactory()
                                                            .withShaderStoragePath(_root.generic_string())
                                                            .withCachedStoragePath((_root / "cache").generic_string())
                                                            .withProcessorFactory(&::ya::shader_slang::makeProcessor)
                                                            .FactoryNew());
    _render->setShaderStorage(freshStorage);

    std::shared_ptr<GLGraphicsPipeline> cold = createPipeline("Prefetched.slang");
    ASSERT_NE(cold, nullptr);
    EXPECT_EQ(centreOf(drawFrame(*cold)), kBluePixel)
        << "the first load reads the file as it is now, not the module cached under the old text";
    EXPECT_EQ(freshStorage->generation(), 1u) << "one load, one module stored";
}

#endif

} // namespace ya
