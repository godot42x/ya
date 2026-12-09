// ya-ui-render -- instantiate a .yaui document, run the engine layout, dump the tree.
//
// The document is the authoring data; the tree is the layout truth. This program
// deliberately stops there: it writes a manifest (one JSON per document) and never
// paints. A viewer (HTML, React, CI diff) consumes that manifest, so the engine
// stays the only place where geometry is decided.
#include "GUI/Layout/UICanvasLayout.h"
#include "GUI/Widgets/UIDocument.h"
#include "GUI/Widgets/UITypeRegistry.h"
#include "GUI/Widgets/WidgetTree.h"
#include "GUI/Widgets/WidgetTreeDump.h"
#include "GUI/Widgets/UIFrameSnapshotDump.h"
#include "Core/Log.h"
#include "GUI/Compose/GUIRenderSurface.h"
#include "GUI/Compose/GUISnapshotRecord.h"
#include "RHI/Backend/TextureLibrary.h"
#include "RHI/Core/CommandBuffer.h"
#include "RHI/Core/ImageResource.h"
#include "RHI/Render.h"
#include "RHI/Shader.h"
#include "RHI/ShaderSlang/Processor.h"
#include "Render2D/ScreenDraw.h"
#include "Render2D/ScreenDrawSession.h"

#include "Render/Resources/FontManager.h"

#include <cxxopts.hpp>
#include <nlohmann/json.hpp>

#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

namespace
{

/// Text layouts need a font even when nothing is painted. These are synthetic
/// (fixed advance per glyph), the same shape the headless Workbench uses, so the
/// output is identical on every machine -- determinism is the whole point.
void registerSyntheticFonts()
{
    const uint32_t sizes[] = {11, 12, 14, 16, 20, 28};
    for (const uint32_t fontSize : sizes) {
        auto font        = std::make_shared<ya::Font>();
        font->fontSize   = static_cast<float>(fontSize);
        font->lineHeight = static_cast<float>(fontSize) * 1.3125f;
        font->ascent     = static_cast<float>(fontSize);
        for (uint32_t codePoint = 0; codePoint < 128; ++codePoint) {
            ya::Character character;
            character.advance  = {static_cast<float>(fontSize) * 0.6041667f, 0.0f};
            character.bInAtlas = true;
            font->characters[codePoint] = character;
        }
        ya::FontManager::get()->registerFont(ya::DEFAULT_RUNTIME_FONT_NAME, fontSize, std::move(font));
    }
}

bool readJson(const std::string& path, nlohmann::json& out)
{
    std::ifstream file(path);
    if (!file) {
        std::cerr << "ya-ui-render: cannot open '" << path << "'\n";
        return false;
    }
    try {
        file >> out;
    }
    catch (const std::exception& error) {
        std::cerr << "ya-ui-render: '" << path << "' is not valid JSON: " << error.what() << "\n";
        return false;
    }
    return true;
}

/// 24-bit bottom-up BMP. Local on purpose: the host's writer is private to it, and a
/// screenshot tool that depends on the host to save a file pulls SDL into a CLI.
bool writeBmp24(const std::string& path, uint32_t width, uint32_t height, const uint8_t* rgba)
{
    const uint32_t rowBytes  = width * 3;
    const uint32_t padding   = (4 - (rowBytes % 4)) % 4;
    const uint32_t imageSize = (rowBytes + padding) * height;
    std::vector<uint8_t> header(54, 0);
    header[0] = 'B';
    header[1] = 'M';
    const uint32_t fileSize = 54 + imageSize;
    std::memcpy(header.data() + 2, &fileSize, 4);
    const uint32_t offset = 54;
    std::memcpy(header.data() + 10, &offset, 4);
    const uint32_t dibSize = 40;
    std::memcpy(header.data() + 14, &dibSize, 4);
    std::memcpy(header.data() + 18, &width, 4);
    std::memcpy(header.data() + 22, &height, 4);
    const uint16_t planes = 1, bpp = 24;
    std::memcpy(header.data() + 26, &planes, 2);
    std::memcpy(header.data() + 28, &bpp, 2);
    std::memcpy(header.data() + 34, &imageSize, 4);

    std::ofstream out(path, std::ios::binary);
    if (!out) {
        return false;
    }
    out.write(reinterpret_cast<const char*>(header.data()), static_cast<std::streamsize>(header.size()));
    std::vector<uint8_t> row(rowBytes + padding, 0);
    for (uint32_t y = height; y-- > 0;)
    {
        const uint8_t* src = rgba + static_cast<size_t>(y) * width * 4;
        for (uint32_t x = 0; x < width; ++x)
        {
            row[x * 3 + 0] = src[x * 4 + 2];
            row[x * 3 + 1] = src[x * 4 + 1];
            row[x * 3 + 2] = src[x * 4 + 0];
        }
        out.write(reinterpret_cast<const char*>(row.data()), static_cast<std::streamsize>(row.size()));
    }
    return out.good();
}

/// Render one laid-out tree with no window, no swapchain and nothing to present to.
///
/// The device is created with no startup surfaces (the backend builds an offscreen
/// queue plan for that), the target is a GUI-owned image instead of a swapchain
/// image, and the recording is the same function the window hosts call.
/// The loader finds no ICD on its own: the GUI hosts run AppBootstrap, which
/// points VK_ICD_FILENAMES at the repo's Vulkan SDK. A CLI entry point has to do
/// the same or vkCreateInstance fails with VK_ERROR_INCOMPATIBLE_DRIVER while
/// every windowed app works. Duplicated here (10 lines) rather than linking the
/// GUI host and dragging SDL into a screenshot tool.
void pointLoaderAtBundledIcd()
{
#if defined(__APPLE__)
    if (std::getenv("VK_ICD_FILENAMES") != nullptr) {
        return;
    }
    std::error_code ec;
    const auto      exeDir = std::filesystem::weakly_canonical(std::filesystem::path("/proc/self/exe"), ec);
    (void)exeDir;
    auto current = std::filesystem::current_path(ec);
    for (int depth = 0; depth < 6 && !current.empty(); ++depth) {
        const auto sdk = current / "Engine/ThirdParty/VulkanSDK";
        if (std::filesystem::exists(sdk, ec)) {
            for (const auto& entry : std::filesystem::directory_iterator(sdk, ec)) {
                const auto icd = entry.path() / "macOS/share/vulkan/icd.d/MoltenVK_icd.json";
                if (std::filesystem::exists(icd, ec)) {
                    setenv("VK_ICD_FILENAMES", icd.string().c_str(), 0);
                    // Validation layers are only found if the loader is pointed
                    // at the same SDK the ICD came from; the GUI hosts get this
                    // from AppBootstrap, a CLI has to do it itself.
                    const auto layerDir = entry.path() / "macOS/share/vulkan/explicit_layer.d";
                    if (std::filesystem::is_directory(layerDir, ec)) {
                        setenv("VK_LAYER_PATH", layerDir.string().c_str(), 0);
                    }
                    return;
                }
            }
        }
        current = current.parent_path();
    }
#endif
}

/// The offscreen device and the 2D stack it needs, created before the document is
/// laid out: text resolves its Font at layout time, so a device that appears after
/// the tree exists cannot give those fonts a glyph atlas.
struct FGpuShotDevice
{
    std::unique_ptr<ya::IRender> render;
    std::shared_ptr<ya::ShaderStorage> shaderStorage;
    ya::ScreenDrawSession session;
};

FGpuShotDevice gGpuShotDevice;

/// Load the same UI font stack a GUI host loads, so text draw items reference fonts
/// that have a real atlas instead of the layout-only synthetic stand-ins.
bool loadShotFonts(ya::IRender& render)
{
    if (!ya::FontManager::get()->loadUiFontStack(render, "inter", 18)) {
        std::cerr << "ya-ui-render: could not load the UI font stack; text will be missing\n";
        return false;
    }
    return true;
}

/// Release everything in the order the device requires: recorder caches (they retain
/// font atlas textures), then the process-wide font atlases, then the device.
void teardownGpuShotDevice()
{
    gGpuShotDevice.session.destroy();
    // Tree and fonts are gone by now, so the device can actually be destroyed; the
    // clearCache call releases the atlases that used to abort this on the way out.
    ya::FontManager::get()->clearCache();
    if (gGpuShotDevice.render)
    {
        gGpuShotDevice.render->waitIdle();
        gGpuShotDevice.render->destroy();
        gGpuShotDevice.render.reset();
    }
}

bool prepareGpuShotDevice()
{
    ya::Logger::init();
    pointLoaderAtBundledIcd();

    ya::RenderCreateInfo createInfo{};
    createInfo.renderAPI = ya::ERenderAPI::Vulkan;

    // The backend does not own the shader pipeline: every host injects a storage
    // before init, and pipeline creation dereferences it. A CLI entry point has to
    // do the same or the first pipeline build walks a null pointer.
    gGpuShotDevice.shaderStorage = std::make_shared<ya::ShaderStorage>(
        ya::ShaderProcessorFactory()
            .withShaderStoragePath("Engine/Shader/Slang")
            .withCachedStoragePath("Engine/Intermediate/Shader/Slang")
            .withProcessorFactory(&::ya::shader_slang::makeProcessor)
            .FactoryNew());

    gGpuShotDevice.render.reset(ya::IRender::create(createInfo));
    if (!gGpuShotDevice.render)
    {
        std::cerr << "ya-ui-render: the offscreen device could not be created\n";
        return false;
    }
    gGpuShotDevice.render->setShaderStorage(gGpuShotDevice.shaderStorage);
    if (!gGpuShotDevice.render->init(createInfo))
    {
        std::cerr << "ya-ui-render: the offscreen device could not be initialised\n";
        return false;
    }
    if (!gGpuShotDevice.session.prepare(*gGpuShotDevice.render, ya::EFormat::R8G8B8A8_UNORM))
    {
        std::cerr << "ya-ui-render: the 2D programs are not ready; cannot record a compose pass\n";
        return false;
    }
    return loadShotFonts(*gGpuShotDevice.render);
}

int captureGpuShot(const std::string& path, ya::WidgetTree& tree, uint32_t width, uint32_t height)
{
    if (!gGpuShotDevice.render)
    {
        std::cerr << "ya-ui-render: the GPU device was not prepared\n";
        return 1;
    }
    ya::IRender& render = *gGpuShotDevice.render;
    ya::ScreenDrawSession& session = gGpuShotDevice.session;
    auto* factory = render.getResourceFactory();
    auto surface = ya::GUIRenderSurface::createOffscreen(*factory, ya::FGUIRenderSurfaceDesc{
        .label  = "ui-shot",
        .extent = {.width = width, .height = height},
    });
    if (!surface || !surface->isValid())
    {
        std::cerr << "ya-ui-render: the offscreen surface could not be created\n";
        return 1;
    }

    // TWO frames, not one. Glyph pages are uploaded from pending captures: the first
    // frame's text can reference a page that only becomes resident after it. A window
    // host never notices because it draws again next tick; a one-shot shot has to.
    for (int frame = 0; frame < 2; ++frame)
    {
        ya::UIFrameBuildContext buildContext;
        const ya::UIFrameSnapshot snapshot = tree.buildSnapshot(buildContext);

        std::vector<std::shared_ptr<ya::CommandBuffer>> commands;
        render.allocateCommandBuffers(1, commands);
        if (commands.size() != 1)
        {
            std::cerr << "ya-ui-render: no command buffer\n";
            return 1;
        }
        ya::CommandBuffer* recorded = ya::recordGuiSnapshotToSurface(render, *surface, *commands[0], snapshot,
                                                                      {.width = width, .height = height},
                                                                      session.recorderRef(),
                                                                      glm::vec4(0.05f, 0.06f, 0.07f, 1.0f));
        if (recorded == nullptr)
        {
            std::cerr << "ya-ui-render: the frame was not recorded\n";
            return 1;
        }
        render.submitToQueue({commands[0]->getHandle().ptr}, {}, {}, nullptr);
        render.waitIdle();
    }

    auto readback = factory->createBuffer(ya::BufferCreateInfo{
        .label       = "ui-shot.readback",
        .usage       = ya::EBufferUsage::TransferDst,
        .size        = static_cast<uint32_t>(width * height * 4u),
        .memoryUsage = ya::EMemoryUsage::GpuToCpu,
    });
    if (!readback)
    {
        std::cerr << "ya-ui-render: no readback buffer\n";
        return 1;
    }

    std::vector<std::shared_ptr<ya::CommandBuffer>> copyCommands;
    render.allocateCommandBuffers(1, copyCommands);
    auto& copy = *copyCommands[0];
    ya::BufferImageCopy region{};
    region.imageSubresource = {.aspectMask = ya::EImageAspect::Color, .mipLevel = 0, .baseArrayLayer = 0, .layerCount = 1};
    region.imageExtentWidth = width;
    region.imageExtentHeight = height;
    region.imageExtentDepth = 1;
    copy.begin(true);
    copy.transitionImageLayoutAuto(surface->getRenderImage()->getImage(), ya::EImageLayout::TransferSrc);
    copy.copyImageToBuffer(surface->getRenderImage()->getImage(), ya::EImageLayout::TransferSrc, readback.get(), {region});
    copy.bufferMemoryBarrier(readback.get(), ya::EPipelineStage::Transfer, ya::EPipelineStage::Host,
                             ya::EResourceAccess::TransferWrite, ya::EResourceAccess::HostRead);
    if (!copy.end())
    {
        std::cerr << "ya-ui-render: the readback command buffer did not close\n";
        return 1;
    }
    render.submitToQueue({copy.getHandle().ptr}, {}, {}, nullptr);
    render.waitIdle();

    const auto* mapped = readback->map<const uint8_t>();
    if (mapped == nullptr)
    {
        std::cerr << "ya-ui-render: the readback buffer could not be mapped\n";
        return 1;
    }
    std::error_code mkdirEc;
    const std::filesystem::path target(path);
    if (target.has_parent_path()) {
        std::filesystem::create_directories(target.parent_path(), mkdirEc);
    }
    const bool written = writeBmp24(path, width, height, mapped);
    readback->unmap();
    if (!written)
    {
        std::cerr << "ya-ui-render: cannot write '" << path << "'\n";
        return 1;
    }
    std::cout << "ya-ui-render: " << path << " (" << width << "x" << height << ", offscreen GPU, no window)\n";

    // Shut the device down explicitly: the host does the same, and a bare destructor
    // leaves the 2D session holding handles from a device that is being torn down.
    // Release the device-owned handles in reverse creation order BEFORE the device
    // goes away: destroying the device first leaves the readback buffer pointing at
    // freed memory (A_REPORTED as a VMA leak, then a crash in the buffer's dtor).
    // Reverse order matters twice over. The recorder caches descriptor sets that
    // retain font atlas textures, so it has to go first; the process-wide font cache
    // then releases the atlases themselves; only then may the device be destroyed,
    // or vkDestroyImageView runs against a dead device (VMA leak + abort).
    return 0;
}

} // namespace

int main(int argc, char** argv)
{
    cxxopts::Options options("ya-ui-render", "Project a .yaui document to a layout manifest");
    options.add_options()
        ("input", "the .yaui document", cxxopts::value<std::string>())
        ("o,out", "output directory (default: out)", cxxopts::value<std::string>()->default_value("out"))
        ("size", "logical extent WxH (default: 1920x1080)", cxxopts::value<std::string>()->default_value("1920x1080"))
        ("dump-paint", "Dump the painted draw items (fills/text/sprites) to path", cxxopts::value<std::string>())
        ("gpu-shot", "Render the document on an offscreen GPU device into a BMP (no window, no swapchain)", cxxopts::value<std::string>())
        ("h,help", "print this help");

    cxxopts::ParseResult result;
    try {
        options.parse_positional({"input"});
        result = options.parse(argc, argv);
    }
    catch (const std::exception& error) {
        std::cerr << "ya-ui-render: " << error.what() << "\n" << options.help() << "\n";
        return 2;
    }
    if (result.count("help") > 0 || result.count("input") == 0) {
        std::cout << options.help() << "\n";
        return result.count("help") > 0 ? 0 : 2;
    }

    uint32_t width  = 1920;
    uint32_t height = 1080;
    {
        const std::string text = result["size"].as<std::string>();
        const auto        x    = text.find('x');
        try {
            if (x != std::string::npos) {
                width  = static_cast<uint32_t>(std::stoul(text.substr(0, x)));
                height = static_cast<uint32_t>(std::stoul(text.substr(x + 1)));
            }
        }
        catch (const std::exception&) {
            std::cerr << "ya-ui-render: bad --size '" << text << "', expected WxH\n";
            return 2;
        }
    }

    nlohmann::json json;
    if (!readJson(result["input"].as<std::string>(), json)) {
        return 1;
    }

    auto document = ya::UIDocument::fromJson(json);
    if (!document) {
        std::cerr << "ya-ui-render: the document was rejected (see the engine log above)\n";
        return 1;
    }

    // Fonts resolve at layout time, so the device has to exist first: a glyph atlas
    // that appears after the tree is built is a glyph atlas nobody references.
    const bool bGpuShot = result.count("gpu-shot") > 0;
    if (bGpuShot && !prepareGpuShotDevice()) {
        return 1;
    }
    if (!bGpuShot) {
        registerSyntheticFonts();
    }

    ya::UIElementRef root = document->instantiate();
    if (!root) {
        std::cerr << "ya-ui-render: instantiate() failed; check typeId '" << document->typeId << "'\n";
        return 1;
    }

    int shotResult = 0;

    // The tree is scoped: its widgets hold shared_ptr<Font> to the process-wide
    // atlases, and a device torn down while those are alive aborts on the way out.
    // Destroying the tree first is what makes a clean exit possible at all.
    {
        ya::WidgetTree tree(ya::Extent2D{width, height});

        // The document root fills the canvas: anchor span 0..1 makes both axes
        // stretch, so the authored fixed size is ignored (see UICanvasLayout).
        ya::FCanvasSlotArgs slot;
        slot.anchorMin = {0.0f, 0.0f};
        slot.anchorMax = {1.0f, 1.0f};
        tree.attachToLayer(ya::WidgetTree::ELayer::Content, root, slot);
        tree.layout();

        if (bGpuShot) {
            shotResult = captureGpuShot(result["gpu-shot"].as<std::string>(), tree, width, height);
        }
        else {
            nlohmann::json manifest          = ya::dumpWidgetTree(tree);
            manifest["source"]              = result["input"].as<std::string>();
            manifest["logicalExtentPoints"] = {{"width", width}, {"height", height}};

            // Paint, not just layout. Layout says where a node is; the snapshot says
            // what it draws there (fills, text, sprite slices). A viewer that only
            // reads the tree can only draw boxes, which makes a correct UI look broken.
            if (result.count("dump-paint") > 0) {
                ya::UIFrameBuildContext buildContext;
                const ya::UIFrameSnapshot snapshot = tree.buildSnapshot(buildContext);
                const std::string paintPath = result["dump-paint"].as<std::string>();
                std::ofstream paint(paintPath);
                if (!paint) {
                    std::cerr << "ya-ui-render: cannot write '" << paintPath << "'\n";
                    return 1;
                }
                paint << ya::dumpUIFrameSnapshot(snapshot).dump(2) << "\n";
                std::cout << "ya-ui-render: " << paintPath << " (" << snapshot.items.size() << " draw items)\n";
            }

            std::error_code ec;
            std::filesystem::create_directories(result["out"].as<std::string>(), ec);
            const std::string path = result["out"].as<std::string>() + "/layout.json";
            std::ofstream     file(path);
            if (!file) {
                std::cerr << "ya-ui-render: cannot write '" << path << "'\n";
                return 1;
            }
            file << manifest.dump(2) << "\n";
            std::cout << "ya-ui-render: " << path << "\n";
        }
    }

    if (bGpuShot) {
        teardownGpuShotDevice();
        return shotResult;
    }
    return 0;
}
