#include "RHI/Core/TextureUploadService.h"

#include "RHI/Core/Buffer.h"
#include "RHI/Core/CommandBuffer.h"
#include "RHI/Core/Image.h"
#include "RHI/Render.h"

#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <vector>

namespace ya
{

namespace
{

class SpecStagingBuffer final : public IBuffer
{
  private:
    std::string  _name = "Test.Staging";
    EBufferUsage _usage = EBufferUsage::TransferSrc;
    uint32_t     _size  = 1024;

  public:
    bool writeData(const void*, uint32_t = 0, uint32_t = 0) override { return true; }
    bool flush(uint32_t = 0, uint32_t = 0) override { return true; }
    void unmap() override {}
    BufferHandle getHandle() const override
    {
        return BufferHandle{reinterpret_cast<void*>(static_cast<uintptr_t>(_size + 1))};
    }
    uint32_t getSize() const override { return _size; }
    EBufferUsage getUsage() const override { return _usage; }
    bool isHostVisible() const override { return true; }
    const std::string& getName() const override { return _name; }

  protected:
    void mapInternal(void** ptr) override { *ptr = nullptr; }
};

class UploadTestImage final : public IImage
{
  private:
    ImageCreateInfo _desc;

  public:
    explicit UploadTestImage(const ImageCreateInfo& desc) : _desc(desc) {}

    ImageHandle getHandle() const override
    {
        return ImageHandle{reinterpret_cast<void*>(static_cast<uintptr_t>(_desc.extent.width + 1))};
    }
    uint32_t getWidth() const override { return _desc.extent.width; }
    uint32_t getHeight() const override { return _desc.extent.height; }
    EFormat::T getFormat() const override { return _desc.format; }
    uint32_t getMipLevels() const override { return _desc.mipLevels; }
    uint32_t getArrayLayers() const override { return _desc.arrayLayers; }
    EImageUsage::T getUsage() const override { return _desc.usage; }
    EImageLayout::T getCompatibilityLayout() const override { return _desc.initialLayout; }
    void setDebugName(const std::string& name) override { _desc.label = name; }
};

class RecordingCommandSink : public ICommandSink
{
  public:
    struct TransitionRecord
    {
        EImageLayout::T oldLayout = EImageLayout::Undefined;
        EImageLayout::T newLayout = EImageLayout::Undefined;
        bool            hasRange  = false;
    };

    std::vector<TransitionRecord>       transitions;
    std::vector<CommandBufferImageCopy> copies;
    uint32_t                      generateMipmapsCount   = 0;
    /// The layout the service asked mip generation to leave the image in: a successful generation
    /// owns the last transition itself, so the request is the only place the caller's intent shows.
    EImageLayout::T               requestedMipLayout = EImageLayout::Undefined;
    /// The reduction the service asked for: the mode is the contract, so a test must be able to see
    /// that the service passed an explicit LinearBlit rather than the Undefined sentinel.
    EMipGenerationMode            requestedMipMode   = EMipGenerationMode::Undefined;
    bool                          bMipmapsSupported      = true;

    void execute(const CommandStream& stream) override { replayCommands(*this, stream); }
    void flush() override {}
    CommandBufferHandle getHandle() const override { return {}; }
    bool begin(bool = false) override { return true; }
    bool end() override { return true; }
    void reset() override {}
    void applyTransitionImageLayout(const CommandImageTransition& info)
    {
        transitions.push_back({
            .oldLayout = info.oldLayout,
            .newLayout = info.newLayout,
            .hasRange  = info.bHasRange,
        });
    }
    bool generateMipmaps(IImage*, EImageLayout::T, EImageLayout::T targetLayout, EMipGenerationMode mode) override
    {
        ++generateMipmapsCount;
        requestedMipLayout = targetLayout;
        requestedMipMode   = mode;
        return bMipmapsSupported;
    }
    void applyCopyBufferToImage(const CommandBufferImageCopy& info) { copies.push_back(info); }

    /// The layout the image is left in -- the fact a caller depends on. How many barriers got it
    /// there is the service's business: an upload that merges two transitions is still correct, and
    /// a test that counted them failed on the merge instead of on the picture.
    EImageLayout::T finalLayout() const
    {
        return transitions.empty() ? EImageLayout::Undefined : transitions.back().newLayout;
    }
    void applyBindPipeline(IGraphicsPipeline*) {}
    void applyBindComputePipeline(IComputePipeline*) {}
    void applyBindVertexBuffer(uint32_t, const IBuffer*, uint64_t) {}
    void applyBindIndexBuffer(IBuffer*, uint64_t, bool) {}
    void applyDraw(uint32_t, uint32_t, uint32_t, uint32_t) {}
    void applyDrawIndexed(uint32_t, uint32_t, uint32_t, int32_t, uint32_t) {}
    void applyDrawIndirect(IBuffer*, uint64_t, uint32_t, uint32_t) {}
    void applyDrawIndexedIndirect(IBuffer*, uint64_t, uint32_t, uint32_t) {}
    void applyDrawIndexedIndirectCount(const CommandIndirectCount&) {}
    void applyFillBuffer(const CommandFillBuffer&) {}
    void applyBufferMemoryBarrier(const CommandBufferBarrier&) {}
    void applySetViewport(float, float, float, float, float, float) {}
    void applySetScissor(int32_t, int32_t, uint32_t, uint32_t) {}
    void applySetCullMode(ECullMode::T) {}
    void applySetPolygonMode(EPolygonMode::T) {}
    void applySetDepthBias(float, float, float) {}
    void applyBindDescriptorSets(const CommandDescriptorBinding&) {}
    void applyPushConstants(IPipelineLayout*, EShaderStage::T, uint32_t, uint32_t, const void*) {}
    void applyCopyBuffer(const CommandBufferCopy&) {}
    void applyDispatch(uint32_t, uint32_t, uint32_t) {}
    void applyDispatchIndirect(IBuffer*, uint64_t) {}
    void applyCopyImageToBuffer(const CommandImageBufferCopy&) {}
    void applyCopyImage(const CommandImageCopy&) {}
    void applyBeginRendering(const RenderingInfo&) {}
    void applyEndRendering(const RenderingInfo&) {}
    void applyDebugBeginLabel(const char*, const float*) {}
    void applyDebugEndLabel() {}
    void applyBeginGpuPass(const char*) {}
    void applyEndGpuPass() {}
    void applyUnsupported(const Command&) {}
};

struct RecordingCommandBuffer
{
    RecordingCommandSink     sink;
    CommandBuffer buffer{sink};

    RecordingCommandBuffer() { buffer.setFlushPolicy(ECommandFlushPolicy::PerCommand); }
};

class UploadTestRender final : public IRender
{
  public:
    CommandBuffer* recorded = nullptr;

    void destroy() override {}
    void setShaderStorage(std::shared_ptr<ShaderStorage>) override {}
    std::shared_ptr<ShaderStorage> getShaderStorage() override { return nullptr; }
    void allocateCommandBuffers(uint32_t, std::vector<std::shared_ptr<CommandBuffer>>&) override {}
    void waitIdle() override {}
    CommandBuffer* beginIsolateCommands(const std::string& = "") override
    {
        return recorded && recorded->begin(true) ? recorded : nullptr;
    }
    void endIsolateCommands(CommandBuffer* commandBuffer) override
    {
        if (commandBuffer) {
            commandBuffer->end();
        }
    }
    IDescriptorSetHelper* getDescriptorHelper() override { return nullptr; }
    IRenderResourceFactory* getResourceFactory() override { return nullptr; }
    void submitToQueue(const std::vector<void*>&, const std::vector<void*>&, const std::vector<void*>&, void* = nullptr) override {}
    void* createSemaphore(const char* = nullptr) override { return nullptr; }
    void destroySemaphore(void*) override {}
};

std::shared_ptr<UploadTestImage> makeUploadImage(uint32_t mipLevels = 1)
{
    return std::make_shared<UploadTestImage>(ImageCreateInfo{
        .label      = "Test.Upload",
        .format     = EFormat::R8G8B8A8_UNORM,
        .extent     = {.width = 16, .height = 16, .depth = 1},
        .mipLevels  = mipLevels,
        .arrayLayers = 1,
        .samples    = ESampleCount::Sample_1,
        .usage      = static_cast<EImageUsage::T>(EImageUsage::Sampled | EImageUsage::TransferDst),
    });
}

BufferImageCopy makeCopyRegion(uint32_t mipLevel)
{
    return BufferImageCopy{
        .bufferOffset     = 0,
        .bufferRowLength  = 0,
        .bufferImageHeight = 0,
        .imageSubresource = {
            .aspectMask     = EImageAspect::Color,
            .mipLevel       = mipLevel,
            .baseArrayLayer = 0,
            .layerCount     = 1,
        },
        .imageOffsetX     = 0,
        .imageOffsetY     = 0,
        .imageOffsetZ     = 0,
        .imageExtentWidth = 16,
        .imageExtentHeight = 16,
        .imageExtentDepth = 1,
    };
}

} // namespace

TEST(TextureUploadServiceTest, UploadCopiesTheRequestedRegionAndEndsInTheFinalLayout)
{
    RecordingCommandBuffer cmdBuf;
    UploadTestRender render;
    render.recorded = &cmdBuf.buffer;

    auto image = makeUploadImage();
    auto staging = std::make_shared<SpecStagingBuffer>();

    TextureUploadService service;
    uint32_t outMipLevels = 0;
    ASSERT_TRUE(service.upload(
        render,
        TextureUploadRequest{
            .image   = image,
            .staging = staging,
            .regions = {makeCopyRegion(0)},
            .finalLayout = EImageLayout::ShaderReadOnlyOptimal,
            .label   = "Test.Upload",
        },
        &outMipLevels));

    EXPECT_EQ(outMipLevels, 1u);
    // The image must start undefined (nothing to preserve) and be left readable: both are data
    // facts, unlike the number of barriers in between.
    ASSERT_FALSE(cmdBuf.sink.transitions.empty());
    EXPECT_EQ(cmdBuf.sink.transitions.front().oldLayout, EImageLayout::Undefined);
    EXPECT_EQ(cmdBuf.sink.finalLayout(), EImageLayout::ShaderReadOnlyOptimal);

    ASSERT_EQ(cmdBuf.sink.copies.size(), 1u);
    ASSERT_EQ(cmdBuf.sink.copies[0].regions.size(), 1u);
    EXPECT_EQ(cmdBuf.sink.copies[0].image, image.get());
    EXPECT_EQ(cmdBuf.sink.copies[0].regions[0].imageSubresource.mipLevel, 0u);
}

TEST(TextureUploadServiceTest, UploadUsesProvidedSubresourceRanges)
{
    RecordingCommandBuffer cmdBuf;
    UploadTestRender render;
    render.recorded = &cmdBuf.buffer;

    const ImageSubresourceRange cubeRange{
        .aspectMask     = EImageAspect::Color,
        .baseMipLevel   = 0,
        .levelCount     = 1,
        .baseArrayLayer = 0,
        .layerCount     = 6,
    };

    TextureUploadService service;
    ASSERT_TRUE(service.upload(
        render,
        TextureUploadRequest{
            .image         = makeUploadImage(),
            .staging       = std::make_shared<SpecStagingBuffer>(),
            .regions       = {makeCopyRegion(0)},
            .uploadRange   = cubeRange,
            .finalizeRange = cubeRange,
            .finalLayout   = EImageLayout::ShaderReadOnlyOptimal,
            .label         = "Test.Cube",
        }));

    ASSERT_FALSE(cmdBuf.sink.transitions.empty());
    for (const auto& transition : cmdBuf.sink.transitions) {
        EXPECT_TRUE(transition.hasRange) << "a subresource upload must state its range, or it silently covers the whole image";
    }
    EXPECT_EQ(cmdBuf.sink.finalLayout(), EImageLayout::ShaderReadOnlyOptimal);
}

TEST(TextureUploadServiceTest, UploadRejectsInvalidRequests)
{
    RecordingCommandBuffer cmdBuf;
    UploadTestRender render;
    render.recorded = &cmdBuf.buffer;

    TextureUploadService service;
    EXPECT_FALSE(service.upload(render, TextureUploadRequest{
        .image   = nullptr,
        .staging = std::make_shared<SpecStagingBuffer>(),
        .regions = {makeCopyRegion(0)},
    }));
    EXPECT_FALSE(service.upload(render, TextureUploadRequest{
        .image   = makeUploadImage(),
        .staging = nullptr,
        .regions = {makeCopyRegion(0)},
    }));
    EXPECT_FALSE(service.upload(render, TextureUploadRequest{
        .image   = makeUploadImage(),
        .staging = std::make_shared<SpecStagingBuffer>(),
    }));
    EXPECT_TRUE(cmdBuf.sink.copies.empty());
}

TEST(TextureUploadServiceTest, UploadMipGenerationFailureKeepsBaseLevel)
{
    RecordingCommandBuffer cmdBuf;
    cmdBuf.sink.bMipmapsSupported = false;
    UploadTestRender render;
    render.recorded = &cmdBuf.buffer;

    TextureUploadService service;
    uint32_t outMipLevels = 0;
    ASSERT_TRUE(service.upload(
        render,
        TextureUploadRequest{
            .image            = makeUploadImage(4),
            .staging          = std::make_shared<SpecStagingBuffer>(),
            .regions          = {makeCopyRegion(0)},
            .bGenerateMipmaps = true,
            .finalLayout      = EImageLayout::ShaderReadOnlyOptimal,
            .label            = "Test.Mips",
        },
        &outMipLevels));

    EXPECT_EQ(outMipLevels, 1u);
    EXPECT_EQ(cmdBuf.sink.generateMipmapsCount, 1u);
    // The service passes an explicit reduction, never the Undefined sentinel: that explicitness is
    // the whole point of carrying the mode, so a regression to a silent default fails here.
    EXPECT_EQ(cmdBuf.sink.requestedMipMode, EMipGenerationMode::LinearBlit);
    // A refused mip generation leaves the base level usable: the image still ends readable, and the
    // reported mip count says only the base level survived.
    EXPECT_EQ(cmdBuf.sink.finalLayout(), EImageLayout::ShaderReadOnlyOptimal);
}

TEST(TextureUploadServiceTest, UploadMipGenerationSuccessKeepsImageMipCount)
{
    RecordingCommandBuffer cmdBuf;
    UploadTestRender render;
    render.recorded = &cmdBuf.buffer;

    TextureUploadService service;
    uint32_t outMipLevels = 0;
    ASSERT_TRUE(service.upload(
        render,
        TextureUploadRequest{
            .image            = makeUploadImage(4),
            .staging          = std::make_shared<SpecStagingBuffer>(),
            .regions          = {makeCopyRegion(0)},
            .bGenerateMipmaps = true,
            .finalLayout      = EImageLayout::ShaderReadOnlyOptimal,
            .label            = "Test.Mips",
        },
        &outMipLevels));

    EXPECT_EQ(outMipLevels, 4u);
    EXPECT_EQ(cmdBuf.sink.generateMipmapsCount, 1u);
    EXPECT_EQ(cmdBuf.sink.requestedMipMode, EMipGenerationMode::LinearBlit);
    EXPECT_EQ(cmdBuf.sink.requestedMipLayout, EImageLayout::ShaderReadOnlyOptimal);
}

} // namespace ya
