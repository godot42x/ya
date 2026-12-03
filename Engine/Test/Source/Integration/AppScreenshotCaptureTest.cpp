#include "GameRuntime/Automation/AppScreenshotCapture.h"
#include "GameRuntime/App.h"

#include "RHI/Render.h"
#include "RHI/Core/ImageResource.h"

#include <atomic>
#include <filesystem>
#include <gtest/gtest.h>

namespace ya
{

namespace
{

class TestBuffer final : public IBuffer
{
  private:
    std::string _name;
    uint32_t    _size = 0;
    EBufferUsage _usage = EBufferUsage::None;

  public:
    explicit TestBuffer(const BufferCreateInfo& desc)
        : _name(desc.label), _size(desc.size), _usage(desc.usage)
    {}

    bool writeData(const void*, uint32_t = 0, uint32_t = 0) override { return true; }
    bool flush(uint32_t = 0, uint32_t = 0) override { return true; }
    void unmap() override {}
    BufferHandle getHandle() const override { return {}; }
    uint32_t getSize() const override { return _size; }
    EBufferUsage getUsage() const override { return _usage; }
    bool isHostVisible() const override { return true; }
    const std::string& getName() const override { return _name; }

  protected:
    void mapInternal(void** ptr) override { *ptr = nullptr; }
};

class TestImage final : public IImage
{
  private:
    ImageCreateInfo _desc;

  public:
    explicit TestImage(const ImageCreateInfo& desc)
        : _desc(desc)
    {}

    ImageHandle getHandle() const override { return ImageHandle{reinterpret_cast<void*>(0x1)}; }
    uint32_t getWidth() const override { return _desc.extent.width; }
    uint32_t getHeight() const override { return _desc.extent.height; }
    EFormat::T getFormat() const override { return _desc.format; }
    uint32_t getMipLevels() const override { return _desc.mipLevels; }
    uint32_t getArrayLayers() const override { return _desc.arrayLayers; }
    EImageUsage::T getUsage() const override { return _desc.usage; }
    EImageLayout::T getCompatibilityLayout() const override { return _desc.initialLayout; }
    void setDebugName(const std::string& name) override { _desc.label = name; }
};

class TestImageView final : public IImageView
{
  public:
    TestImageView(std::shared_ptr<IImage> image, const ImageViewCreateInfo& desc)
    {
        _image = image.get();
        _subresourceRange = ImageSubresourceRange{
            .aspectMask     = desc.aspectFlags,
            .baseMipLevel   = desc.baseMipLevel,
            .levelCount     = desc.levelCount,
            .baseArrayLayer = desc.baseArrayLayer,
            .layerCount     = desc.layerCount,
        };
    }

    ImageViewHandle getHandle() const override { return ImageViewHandle{reinterpret_cast<void*>(0x2)}; }
    EFormat::T getFormat() const override { return _image ? _image->getFormat() : EFormat::Undefined; }
    void setDebugName(const std::string&) override {}
};

class TestResourceFactory final : public IRenderResourceFactory
{
  public:
    std::shared_ptr<IBuffer> createBuffer(const BufferCreateInfo& desc) override
    {
        return std::make_shared<TestBuffer>(desc);
    }

    std::shared_ptr<Sampler> createSampler(const SamplerDesc&) override { return nullptr; }

    std::shared_ptr<IImage> createImage(const ImageCreateInfo& desc) override
    {
        return std::make_shared<TestImage>(desc);
    }

    std::shared_ptr<IImage> importImage(const ImportedImageDesc& desc) override
    {
        return std::make_shared<TestImage>(ImageCreateInfo{
            .label         = desc.label,
            .format        = desc.format,
            .extent        = {.width = desc.extent.width, .height = desc.extent.height, .depth = desc.extent.depth},
            .mipLevels     = desc.mipLevels,
            .arrayLayers   = desc.arrayLayers,
            .usage         = desc.usage,
            .initialLayout = desc.initialLayout,
        });
    }

    std::shared_ptr<IImageView> createImageView(std::shared_ptr<IImage> image, const ImageViewCreateInfo& desc) override
    {
        return std::make_shared<TestImageView>(std::move(image), desc);
    }
};

class TestRender final : public IRender
{
  public:
    TestResourceFactory factory;

    TestRender()
    {
        _renderAPI = ERenderAPI::Vulkan;
    }

    void destroy() override {}
    void setShaderStorage(std::shared_ptr<ShaderStorage>) override {}
    std::shared_ptr<ShaderStorage> getShaderStorage() override { return nullptr; }
    void allocateCommandBuffers(uint32_t, std::vector<std::shared_ptr<CommandBuffer>>&) override {}
    void waitIdle() override {}
    CommandBuffer* beginIsolateCommands(const std::string& = "") override { return nullptr; }
    void endIsolateCommands(CommandBuffer*) override {}
    IDescriptorSetHelper* getDescriptorHelper() override { return nullptr; }
    IRenderResourceFactory* getResourceFactory() override { return &factory; }
    void submitToQueue(const std::vector<void*>&, const std::vector<void*>&, const std::vector<void*>&, void* = nullptr) override {}
    void* createSemaphore(const char* = nullptr) override { return nullptr; }
    void destroySemaphore(void*) override {}
};

std::shared_ptr<ImageResource> makePresentationImage()
{
    auto image = std::make_shared<TestImage>(ImageCreateInfo{
        .label         = "presentation",
        .format        = EFormat::R8G8B8A8_UNORM,
        .extent        = {.width = 320, .height = 180, .depth = 1},
        .mipLevels     = 1,
        .arrayLayers   = 1,
        .usage         = EImageUsage::ColorAttachment | EImageUsage::TransferSrc,
        .initialLayout = EImageLayout::PresentSrcKHR,
    });
    auto view = std::make_shared<TestImageView>(image, ImageViewCreateInfo{
        .label       = "presentation.view",
        .viewType    = EImageViewType::View2D,
        .aspectFlags = EImageAspect::Color,
    });

    return wrapImageResource(std::move(image), std::move(view), "presentation");
}

} // namespace

TEST(AppScreenshotCaptureTest, PresentationRequestRetainsPresentationOwnerUntilReset)
{
    TestRender render;
    AppScreenshotCaptureState state;

    auto presentationImage = makePresentationImage();
    std::weak_ptr<ImageResource> presentationWeak = presentationImage;

    const bool bRequested = AppScreenshotCapture::request(&render,
                                                          OffscreenJobQueueService{},
                                                          nullptr,
                                                          nullptr,
                                                          presentationImage,
                                                          state,
                                                          "Engine/Saved/Screenshot/test.png",
                                                          EAutomationScreenshotTarget::Presentation);
    ASSERT_TRUE(bRequested);

    presentationImage.reset();
    EXPECT_FALSE(presentationWeak.expired());
    EXPECT_TRUE(state.bPendingPresentationCapture);
    EXPECT_NE(state.presentationSourceImage, nullptr);

    AppScreenshotCapture::reset(state);
    EXPECT_TRUE(presentationWeak.expired());
}

TEST(AppScreenshotCaptureTest, ViewportRequestRetainsSourceImageAfterCallerDropsRenderImageOwner)
{
    TestRender render;
    AppScreenshotCaptureState state;

    auto viewportImage = makePresentationImage();
    std::weak_ptr<IImage> viewportImageWeak = viewportImage->getImageShared();

    const bool bRequested = AppScreenshotCapture::request(&render,
                                                          OffscreenJobQueueService{},
                                                          nullptr,
                                                          viewportImage,
                                                          nullptr,
                                                          state,
                                                          "Engine/Saved/Screenshot/test_viewport.png",
                                                          EAutomationScreenshotTarget::Viewport);
    ASSERT_TRUE(bRequested);
    ASSERT_NE(state.pendingJob, nullptr);

    viewportImage.reset();
    EXPECT_FALSE(viewportImageWeak.expired());

    AppScreenshotCapture::reset(state);
    EXPECT_TRUE(viewportImageWeak.expired());
}

TEST(AppScreenshotCaptureTest, RequestRefusalNamesTheMissingLink)
{
    AppScreenshotCaptureState state;
    std::string reason;

    EXPECT_FALSE(AppScreenshotCapture::request(nullptr,
                                              OffscreenJobQueueService{},
                                              nullptr,
                                              nullptr,
                                              nullptr,
                                              state,
                                              "Engine/Saved/Screenshot/x.png",
                                              EAutomationScreenshotTarget::Presentation,
                                              &reason));
    EXPECT_EQ(reason, "no render backend");

    TestRender render;
    reason.clear();
    EXPECT_FALSE(AppScreenshotCapture::request(&render,
                                              OffscreenJobQueueService{},
                                              nullptr,
                                              nullptr,
                                              nullptr,
                                              state,
                                              "",
                                              EAutomationScreenshotTarget::Presentation,
                                              &reason));
    EXPECT_EQ(reason, "empty output path");

    reason.clear();
    EXPECT_FALSE(AppScreenshotCapture::request(&render,
                                              OffscreenJobQueueService{},
                                              nullptr,
                                              nullptr,
                                              nullptr,
                                              state,
                                              "Engine/Saved/Screenshot/x.png",
                                              EAutomationScreenshotTarget::Presentation,
                                              &reason));
    EXPECT_EQ(reason, "no presentation image");

    reason.clear();
    EXPECT_FALSE(AppScreenshotCapture::request(&render,
                                              OffscreenJobQueueService{},
                                              nullptr,
                                              nullptr,
                                              nullptr,
                                              state,
                                              "Engine/Saved/Screenshot/x.png",
                                              EAutomationScreenshotTarget::Viewport,
                                              &reason));
    EXPECT_EQ(reason, "no viewport image");
}

TEST(AppScreenshotCaptureTest, PresentationCopyRecordedWithoutExecutionWritesNoPng)
{
    TestRender render;
    AppScreenshotCaptureState state;
    auto presentationImage = makePresentationImage();
    const std::string path = "Engine/Saved/Screenshot/test_skip_copy.png";
    std::filesystem::remove(path);

    ASSERT_TRUE(AppScreenshotCapture::request(&render,
                                              OffscreenJobQueueService{},
                                              nullptr,
                                              nullptr,
                                              presentationImage,
                                              state,
                                              path,
                                              EAutomationScreenshotTarget::Presentation));

    // Graph builder recorded a copy; the frame never ran it.
    state.bPendingPresentationCapture = false;
    state.bPresentationCopyRecorded   = true;
    state.recordedTick                = 1;
    state.presentationImageIndex      = 0;
    state.presentationCopyExecuted    = std::make_shared<std::atomic<bool>>(false);

    const bool bFinalized = AppScreenshotCapture::tryFinalize(3, &render, state);
    ASSERT_TRUE(bFinalized);
    EXPECT_FALSE(state.bCompleted);
    EXPECT_TRUE(state.bFailed);
    EXPECT_FALSE(std::filesystem::exists(path));
}

} // namespace ya
