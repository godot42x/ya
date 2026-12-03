#include "Graph/RenderGraph.h"
#include "Graph/RenderGraphExecutor.h"
#include "Graph/RenderGraphImportUtils.h"
#include "Graph/RenderGraphResourceRegistry.h"
#include "RHI/Core/RenderingInfoUtils.h"
#include "RHI/Core/FrameUploadArena.h"
#include "RHI/Core/ResourceStateTracker.h"
#include "Core/Common/DeferredDeletionQueue.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <format>
#include <optional>

namespace ya
{

namespace
{

class TestBuffer final : public IBuffer
{
  private:
    std::string  _name;
    EBufferUsage _usage = EBufferUsage::None;
    uint32_t     _size  = 0;

  public:
    explicit TestBuffer(const BufferCreateInfo& desc)
        : _name(desc.label), _usage(desc.usage), _size(desc.size)
    {}

    bool writeData(const void*, uint32_t = 0, uint32_t = 0) override { return true; }
    bool flush(uint32_t = 0, uint32_t = 0) override { return true; }
    void unmap() override {}
    BufferHandle getHandle() const override { return BufferHandle{reinterpret_cast<void*>(static_cast<uintptr_t>(_size + 1))}; }
    uint32_t getSize() const override { return _size; }
    bool isHostVisible() const override { return true; }
    const std::string& getName() const override { return _name; }
    EBufferUsage getUsage() const override { return _usage; }

  protected:
    void mapInternal(void** ptr) override { *ptr = nullptr; }
};

class TestSampler final : public Sampler
{
  public:
    SamplerHandle getHandle() const override { return SamplerHandle{reinterpret_cast<void*>(0x1234)}; }
};

class TestImage final : public IImage
{
  private:
    ImageCreateInfo  _desc;
    EImageLayout::T  _compatibilityLayout = EImageLayout::Undefined;

  public:
    explicit TestImage(const ImageCreateInfo& desc)
        : _desc(desc), _compatibilityLayout(desc.initialLayout)
    {}

    ImageHandle getHandle() const override { return ImageHandle{reinterpret_cast<void*>(static_cast<uintptr_t>(_desc.extent.width + 1))}; }
    uint32_t getWidth() const override { return _desc.extent.width; }
    uint32_t getHeight() const override { return _desc.extent.height; }
    EFormat::T getFormat() const override { return _desc.format; }
    uint32_t getMipLevels() const override { return _desc.mipLevels; }
    uint32_t getArrayLayers() const override { return _desc.arrayLayers; }
    EImageUsage::T getUsage() const override { return _desc.usage; }
    EImageLayout::T getCompatibilityLayout() const override { return _compatibilityLayout; }
    void setDebugName(const std::string& name) override { _desc.label = name; }
};

class TestImageView final : public IImageView
{
  private:
    ImageViewCreateInfo _desc;

  public:
    TestImageView(std::shared_ptr<IImage> image, const ImageViewCreateInfo& desc)
        : _desc(desc)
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

    ImageViewHandle getHandle() const override { return ImageViewHandle{reinterpret_cast<void*>(static_cast<uintptr_t>(_desc.levelCount + 1))}; }
    EFormat::T getFormat() const override { return _image ? _image->getFormat() : EFormat::Undefined; }
    void setDebugName(const std::string& name) override { _desc.label = name; }
};

class TrackedImage final : public IImage
{
  public:
    explicit TrackedImage(std::vector<std::string>* destructionOrder)
        : _destructionOrder(destructionOrder)
    {}

    ~TrackedImage() override
    {
        if (_destructionOrder) {
            _destructionOrder->push_back("image");
        }
    }

    ImageHandle getHandle() const override { return ImageHandle{reinterpret_cast<void*>(0x101)}; }
    uint32_t getWidth() const override { return 1; }
    uint32_t getHeight() const override { return 1; }
    EFormat::T getFormat() const override { return EFormat::R8G8B8A8_UNORM; }
    uint32_t getMipLevels() const override { return 1; }
    uint32_t getArrayLayers() const override { return 1; }
    EImageUsage::T getUsage() const override { return EImageUsage::Sampled; }
    EImageLayout::T getCompatibilityLayout() const override { return EImageLayout::ShaderReadOnlyOptimal; }
    void setDebugName(const std::string&) override {}

  private:
    std::vector<std::string>* _destructionOrder = nullptr;
};

class TrackedImageView final : public IImageView
{
  public:
    TrackedImageView(IImage* image, std::vector<std::string>* destructionOrder)
        : _destructionOrder(destructionOrder)
    {
        _image = image;
        _subresourceRange = ImageSubresourceRange{
            .aspectMask     = EImageAspect::Color,
            .baseMipLevel   = 0,
            .levelCount     = 1,
            .baseArrayLayer = 0,
            .layerCount     = 1,
        };
    }

    ~TrackedImageView() override
    {
        if (_destructionOrder) {
            _destructionOrder->push_back("view");
        }
    }

    ImageViewHandle getHandle() const override { return ImageViewHandle{reinterpret_cast<void*>(0x202)}; }
    EFormat::T getFormat() const override { return _image ? _image->getFormat() : EFormat::Undefined; }
    void setDebugName(const std::string&) override {}

  private:
    std::vector<std::string>* _destructionOrder = nullptr;
};

class TestResourceFactory final : public IRenderResourceFactory
{
  public:
    uint32_t createdBuffers  = 0;
    uint32_t createdImages   = 0;
    uint32_t importedImages  = 0;
    uint32_t createdViews    = 0;
    std::vector<BufferCreateInfo> createdBufferDescs;
    std::vector<ImageCreateInfo>  createdImageDescs;
    std::vector<ImportedImageDesc> importedImageDescs;
    std::vector<std::shared_ptr<IBuffer>> ownedBuffers;
    std::vector<std::shared_ptr<IImage>>  ownedImages;
    std::vector<std::shared_ptr<IImage>>  importedImageStorage;
    std::vector<std::shared_ptr<IImageView>> ownedViews;

    std::shared_ptr<IBuffer> createBuffer(const BufferCreateInfo& desc) override
    {
        ++createdBuffers;
        createdBufferDescs.push_back(desc);
        auto buffer = std::make_shared<TestBuffer>(desc);
        ownedBuffers.push_back(buffer);
        return buffer;
    }

    std::shared_ptr<Sampler> createSampler(const SamplerDesc&) override
    {
        return nullptr;
    }

    std::shared_ptr<IImage> createImage(const ImageCreateInfo& desc) override
    {
        ++createdImages;
        createdImageDescs.push_back(desc);
        auto image = std::make_shared<TestImage>(desc);
        ownedImages.push_back(image);
        return image;
    }

    std::shared_ptr<IImage> importImage(const ImportedImageDesc& desc) override
    {
        ++importedImages;
        importedImageDescs.push_back(desc);
        ImageCreateInfo imageDesc{
            .label       = desc.label,
            .format      = desc.format,
            .extent      = {.width = desc.extent.width, .height = desc.extent.height, .depth = desc.extent.depth},
            .mipLevels   = desc.mipLevels,
            .arrayLayers = desc.arrayLayers,
            .usage       = desc.usage,
            .initialLayout = desc.initialLayout,
        };
        auto image = std::make_shared<TestImage>(imageDesc);
        importedImageStorage.push_back(image);
        return image;
    }

    std::shared_ptr<IImageView> createImageView(std::shared_ptr<IImage> image, const ImageViewCreateInfo& desc) override
    {
        ++createdViews;
        auto view = std::make_shared<TestImageView>(std::move(image), desc);
        ownedViews.push_back(view);
        return view;
    }
};

ImageViewCreateInfo makeFullTestViewDesc(const IImage& image)
{
    const auto format = image.getFormat();
    return ImageViewCreateInfo{
        .viewType    = image.getArrayLayers() > 1 ? EImageViewType::View2DArray : EImageViewType::View2D,
        .aspectFlags = EFormat::isDepthStencilFormat(format) ? EImageAspect::DepthStencil
                       : EFormat::isDepthFormat(format)      ? EImageAspect::Depth
                                                             : EImageAspect::Color,
        .levelCount  = image.getMipLevels(),
        .layerCount  = image.getArrayLayers(),
    };
}

/// Owner-side image resource; defaults to a full-range view like real owners do.
std::shared_ptr<ImageResource> makeTestImageResource(
    std::shared_ptr<IImage>     image,
    std::shared_ptr<IImageView> view = nullptr)
{
    if (!view) {
        view = std::make_shared<TestImageView>(image, makeFullTestViewDesc(*image));
    }
    auto resource       = std::make_shared<ImageResource>();
    resource->image     = std::move(image);
    resource->defaultView = std::move(view);
    return resource;
}

/// Backs a descriptor-only import with an owner-held TestImage (+ optional subresource view).
RGImportedTextureDesc withTestBacking(
    RGImportedTextureDesc              importedDesc,
    std::optional<ImageViewCreateInfo> viewDesc = std::nullopt)
{
    const auto& src   = importedDesc.importDesc;
    auto        image = std::make_shared<TestImage>(ImageCreateInfo{
               .label         = src.label,
               .format        = src.format,
               .extent        = {.width = src.extent.width, .height = src.extent.height, .depth = 1},
               .mipLevels     = src.mipLevels,
               .arrayLayers   = src.arrayLayers,
               .usage         = src.usage,
               .initialLayout = src.initialLayout,
    });
    std::shared_ptr<IImageView> view;
    if (viewDesc) {
        view                          = std::make_shared<TestImageView>(image, *viewDesc);
        importedDesc.subresourceRange = view->getSubresourceRange();
    }
    importedDesc.importDesc.nativeHandle = nullptr;
    importedDesc.resource                = makeTestImageResource(std::move(image), std::move(view));
    return importedDesc;
}

std::shared_ptr<ImageResource> makeOwnedTestTexture(std::string label)
{
    return makeTestImageResource(std::make_shared<TestImage>(ImageCreateInfo{
        .label  = std::move(label),
        .format = EFormat::R16G16B16A16_SFLOAT,
        .extent = {.width = 64, .height = 64, .depth = 1},
        .usage  = EImageUsage::ColorAttachment | EImageUsage::Sampled,
    }));
}

RGTextureHandle importOwnedTestTexture(RenderGraph& graph, const std::shared_ptr<ImageResource>& resource, std::string_view label)
{
    return graph.importTexture(makeImportedTextureDesc(resource, label, EImageLayout::ShaderReadOnlyOptimal));
}

class TestSink : public ICommandSink
{
  public:
    struct TransitionRecord
    {
        EImageLayout::T oldLayout = EImageLayout::Undefined;
        EImageLayout::T newLayout = EImageLayout::Undefined;
    };
    struct BufferBarrierRecord
    {
        EPipelineStage::T  srcStage   = EPipelineStage::None;
        EPipelineStage::T  dstStage   = EPipelineStage::None;
        EResourceAccess::T srcAccess  = EResourceAccess::None;
        EResourceAccess::T dstAccess  = EResourceAccess::None;
        uint64_t           offset     = 0;
        uint64_t           size       = 0;
    };
    struct CopyBufferRecord
    {
        uint64_t size      = 0;
        uint64_t srcOffset = 0;
        uint64_t dstOffset = 0;
    };
    struct CopyImageToBufferRecord
    {
        EImageLayout::T              srcLayout = EImageLayout::Undefined;
        std::vector<BufferImageCopy> regions;
    };

    std::vector<TransitionRecord> transitions;
    std::vector<BufferBarrierRecord> bufferBarriers;
    uint32_t beginRenderingCount = 0;
    uint32_t endRenderingCount   = 0;
    std::vector<CopyBufferRecord> copyBuffers;
    std::vector<CopyImageToBufferRecord> copyImageToBuffers;
    bool lastBeginRenderingHadDepth = false;
    EImageLayout::T lastDepthFinalLayout = EImageLayout::Undefined;
    bool lastBeginRenderingHadResolve = false;
    EResolveMode::T lastResolveMode = EResolveMode::None;
    /// Pass names bracketed by beginGpuPass, in execution order, plus the number of endGpuPass
    /// calls (an unbalanced bracket shows up as a trailing begin with no end).
    std::vector<std::string> gpuPasses;
    uint32_t                 gpuPassEnds = 0;

    void execute(const CommandStream& stream) override { replayCommands(*this, stream); }
    void flush() override {}
    CommandBufferHandle getHandle() const override { return {}; }
    bool begin(bool = false) override { return true; }
    bool end() override { return true; }
    void reset() override {}
    bool generateMipmaps(IImage*, EImageLayout::T, EImageLayout::T, EMipGenerationMode) override { return true; }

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
    void applyBufferMemoryBarrier(const CommandBufferBarrier& info)
    {
        bufferBarriers.push_back({
            .srcStage  = info.srcStage,
            .dstStage  = info.dstStage,
            .srcAccess = info.srcAccess,
            .dstAccess = info.dstAccess,
            .offset    = info.offset,
            .size      = info.size,
        });
    }
    void applySetViewport(float, float, float, float, float, float) {}
    void applySetScissor(int32_t, int32_t, uint32_t, uint32_t) {}
    void applySetCullMode(ECullMode::T) {}
    void applySetPolygonMode(EPolygonMode::T) {}
    void applySetDepthBias(float, float, float) {}
    void applyBindDescriptorSets(const CommandDescriptorBinding&) {}
    void applyPushConstants(IPipelineLayout*, EShaderStage::T, uint32_t, uint32_t, const void*) {}
    void applyCopyBuffer(const CommandBufferCopy& info)
    {
        copyBuffers.push_back({
            .size      = info.size,
            .srcOffset = info.srcOffset,
            .dstOffset = info.dstOffset,
        });
    }
    void applyDispatch(uint32_t, uint32_t, uint32_t) {}
    void applyDispatchIndirect(IBuffer*, uint64_t) {}
    void applyCopyBufferToImage(const CommandBufferImageCopy&) {}
    void applyCopyImageToBuffer(const CommandImageBufferCopy& info)
    {
        copyImageToBuffers.push_back({
            .srcLayout = info.layout,
            .regions   = info.regions,
        });
    }
    void applyCopyImage(const CommandImageCopy&) {}
    void applyBeginRendering(const RenderingInfo& info)
    {
        ++beginRenderingCount;
        lastBeginRenderingHadDepth = info.attachments.depth.has_value();
        lastDepthFinalLayout = info.attachments.depth ? info.attachments.depth->finalLayout : EImageLayout::Undefined;
        lastBeginRenderingHadResolve = !info.attachments.colors.empty() &&
                                       info.attachments.colors.front().resolveImage != nullptr &&
                                       info.attachments.colors.front().resolveImageView != nullptr;
        lastResolveMode = !info.attachments.colors.empty()
            ? info.attachments.colors.front().resolveMode
            : EResolveMode::None;
    }
    void applyEndRendering(const RenderingInfo&) { ++endRenderingCount; }
    void applyTransitionImageLayout(const CommandImageTransition& info)
    {
        if (info.bAutoResolve) {
            if (!info.image) {
                return;
            }
            const ImageSubresourceRange* range = info.bHasRange ? &info.range : nullptr;
            for (const auto& transition : _imageStateTracker.transition(*info.image, info.newLayout, range)) {
                transitions.push_back({
                    .oldLayout = transition.oldState.layout,
                    .newLayout = transition.newState.layout,
                });
            }
            return;
        }
        transitions.push_back({
            .oldLayout = info.oldLayout,
            .newLayout = info.newLayout,
        });
    }
    void applyDebugBeginLabel(const char*, const float*) {}
    void applyDebugEndLabel() {}
    void applyBeginGpuPass(const char* passName) { gpuPasses.emplace_back(passName); }
    void applyEndGpuPass() { ++gpuPassEnds; }
    void applyUnsupported(const Command&) {}

  private:
    ResourceStateTracker _imageStateTracker;
};

struct TestCommandBuffer
{
    TestSink     sink;
    CommandBuffer buffer{sink};

    TestCommandBuffer() { buffer.setFlushPolicy(ECommandFlushPolicy::PerCommand); }
};

std::vector<RGTextureStatePlan> collectTextureStatePlans(const RGCompiledGraph& compiled)
{
    std::vector<RGTextureStatePlan> states;
    for (const auto& passPlan : compiled.passPlans) {
        states.insert(states.end(), passPlan.textureStates.begin(), passPlan.textureStates.end());
    }
    return states;
}

std::vector<RGBufferStatePlan> collectBufferStatePlans(const RGCompiledGraph& compiled)
{
    std::vector<RGBufferStatePlan> states;
    for (const auto& passPlan : compiled.passPlans) {
        states.insert(states.end(), passPlan.bufferStates.begin(), passPlan.bufferStates.end());
    }
    return states;
}

} // namespace

TEST(RenderGraphCoreTest, CreateTextureAllocatesGenerationBackedHandle)
{
    RenderGraph graph;
    const auto  handle = graph.createTexture(RGTextureDesc{
         .label  = "gbuffer.albedo",
         .format = EFormat::R8G8B8A8_UNORM,
         .extent = Extent3D{1280, 720, 1},
         .usage  = EImageUsage::ColorAttachment,
    });

    ASSERT_TRUE(handle.isValid());
    const auto* resource = graph.getTexture(handle);
    ASSERT_NE(resource, nullptr);
    EXPECT_EQ(resource->handle, handle);
    EXPECT_EQ(resource->lifetime, ERGResourceLifetime::Transient);
    EXPECT_EQ(resource->desc.label, "gbuffer.albedo");
}

TEST(RenderGraphCoreTest, ImportTextureStoresImportedDescriptor)
{
    RenderGraph graph;
    const auto  handle = graph.importTexture(withTestBacking(RGImportedTextureDesc{
         .desc = RGTextureDesc{
             .label = "swapchain",
         },
         .importDesc = ImportedImageDesc{
             .label         = "swapchain",
             .format        = EFormat::B8G8R8A8_UNORM,
             .usage         = EImageUsage::ColorAttachment,
             .extent        = Extent3D{1920, 1080, 1},
             .initialLayout = EImageLayout::PresentSrcKHR,
             .finalLayout   = EImageLayout::PresentSrcKHR,
         },
    }));

    const auto* resource = graph.getTexture(handle);
    ASSERT_NE(resource, nullptr);
    ASSERT_TRUE(resource->imported.has_value());
    EXPECT_EQ(resource->lifetime, ERGResourceLifetime::Imported);
    EXPECT_EQ(resource->desc.format, EFormat::B8G8R8A8_UNORM);
    EXPECT_EQ(resource->imported->importDesc.initialLayout, EImageLayout::PresentSrcKHR);
    ASSERT_TRUE(resource->imported->resource);
    EXPECT_EQ(resource->imported->importDesc.nativeHandle,
              static_cast<void*>(resource->imported->resource->getImage()->getHandle()));
    EXPECT_FALSE(resource->imported->subresourceRange.has_value());
    EXPECT_EQ(resource->importKey, (RGImportKey{.label = "swapchain", .scope = 0}));
}

TEST(RenderGraphCoreTest, CreateAndImportBufferTrackSeparateResources)
{
    RenderGraph graph;
    auto importedBacking = std::make_shared<TestBuffer>(BufferCreateInfo{
        .label = "external.readback",
        .usage = EBufferUsage::TransferDst,
        .size = 512,
    });

    const auto transientHandle = graph.createBuffer(RGBufferDesc{
        .label = "frame.uniforms",
        .usage = EBufferUsage::UniformBuffer,
        .size  = 256,
    });
    const auto importedHandle = graph.importBuffer(RGImportedBufferDesc{
        .desc = RGBufferDesc{
            .label = "external.readback",
            .usage = EBufferUsage::TransferDst,
            .size  = 512,
        },
        .buffer = importedBacking.get(),
    });

    const auto* transient = graph.getBuffer(transientHandle);
    const auto* imported  = graph.getBuffer(importedHandle);
    ASSERT_NE(transient, nullptr);
    ASSERT_NE(imported, nullptr);
    EXPECT_EQ(transient->lifetime, ERGResourceLifetime::Transient);
    EXPECT_EQ(imported->lifetime, ERGResourceLifetime::Imported);
    ASSERT_TRUE(imported->imported.has_value());
    EXPECT_EQ(imported->imported->buffer, importedBacking.get());
}

TEST(RenderGraphCoreTest, InvalidHandleLookupReturnsNull)
{
    RenderGraph graph;
    EXPECT_EQ(graph.getTexture(RGTextureHandle{}), nullptr);
    EXPECT_EQ(graph.getBuffer(RGBufferHandle{}), nullptr);
}

TEST(RenderGraphCoreTest, CompileBuildsStableDependencyOrder)
{
    RenderGraph graph;
    const auto  texture = graph.createTexture(RGTextureDesc{
         .label  = "hdr",
         .format = EFormat::R16G16B16A16_SFLOAT,
         .extent = Extent3D{1280, 720, 1},
         .usage  = EImageUsage::ColorAttachment | EImageUsage::Sampled,
    });

    const auto writer = graph.addPass("writer", [&](RGPassBuilder& pass) {
        pass.useColorAttachment(texture);
    });
    const auto reader = graph.addPass("reader", [&](RGPassBuilder& pass) {
        pass.read(texture);
    });

    const auto compiled = graph.compile();
    ASSERT_TRUE(compiled.isValid());
    ASSERT_EQ(compiled.order.size(), 2u);
    EXPECT_EQ(compiled.order[0], writer);
    EXPECT_EQ(compiled.order[1], reader);
    ASSERT_EQ(compiled.dependencies.size(), 1u);
    EXPECT_EQ(compiled.dependencies[0].from, writer);
    EXPECT_EQ(compiled.dependencies[0].to, reader);
    ASSERT_EQ(compiled.passPlans.size(), 2u);
    EXPECT_EQ(compiled.passPlans[0].pass, writer);
    EXPECT_EQ(compiled.passPlans[1].pass, reader);
    EXPECT_EQ(compiled.passPlans[0].kind, ERGPassKind::Raster);
    EXPECT_EQ(compiled.passPlans[1].kind, ERGPassKind::Compute);
    const auto textureStates = collectTextureStatePlans(compiled);
    ASSERT_EQ(textureStates.size(), 2u);
    EXPECT_EQ(textureStates[0].layout, EImageLayout::ColorAttachmentOptimal);
    EXPECT_EQ(textureStates[1].layout, EImageLayout::ShaderReadOnlyOptimal);
}

TEST(RenderGraphCoreTest, CompileTracksTextureReadersBeforeSubsequentWrite)
{
    RenderGraph graph;
    const auto  texture = graph.createTexture(RGTextureDesc{
         .label  = "shared",
         .format = EFormat::R16G16B16A16_SFLOAT,
         .extent = Extent3D{1280, 720, 1},
         .usage  = EImageUsage::ColorAttachment | EImageUsage::Sampled,
    });

    const auto firstWriter = graph.addPass("first-writer", [&](RGPassBuilder& pass) {
        pass.useColorAttachment(texture);
    });
    const auto firstReader = graph.addPass("first-reader", [&](RGPassBuilder& pass) {
        pass.read(texture);
    });
    const auto secondReader = graph.addPass("second-reader", [&](RGPassBuilder& pass) {
        pass.read(texture);
    });
    const auto secondWriter = graph.addPass("second-writer", [&](RGPassBuilder& pass) {
        pass.useColorAttachment(texture);
    });

    const auto compiled = graph.compile();
    ASSERT_TRUE(compiled.isValid());
    ASSERT_EQ(compiled.order.size(), 4u);
    EXPECT_EQ(compiled.order[0], firstWriter);
    EXPECT_EQ(compiled.order[1], firstReader);
    EXPECT_EQ(compiled.order[2], secondReader);
    EXPECT_EQ(compiled.order[3], secondWriter);

    const auto hasDependency = [&compiled](RGPassHandle from, RGPassHandle to)
    {
        return std::find(compiled.dependencies.begin(),
                         compiled.dependencies.end(),
                         RGDependencyEdge{from, to}) != compiled.dependencies.end();
    };
    EXPECT_TRUE(hasDependency(firstWriter, firstReader));
    EXPECT_TRUE(hasDependency(firstWriter, secondReader));
    EXPECT_TRUE(hasDependency(firstWriter, secondWriter));
    EXPECT_TRUE(hasDependency(firstReader, secondWriter));
    EXPECT_TRUE(hasDependency(secondReader, secondWriter));
}

TEST(RenderGraphCoreTest, DescribeCompiledTopologyExportsRealPassOrderAndDependencies)
{
    RenderGraph graph;
    const auto  texture = graph.createTexture(RGTextureDesc{
         .label  = "topology",
         .format = EFormat::R16G16B16A16_SFLOAT,
         .extent = Extent3D{320, 180, 1},
         .usage  = EImageUsage::ColorAttachment | EImageUsage::Sampled,
    });

    const auto writer = graph.addPass("writer", [&](RGPassBuilder& pass) {
        pass.useColorAttachment(texture);
    });
    const auto reader = graph.addPass("reader", [&](RGPassBuilder& pass) {
        pass.read(texture);
        pass.declareCompute();
    });

    const auto compiled = graph.compile();
    ASSERT_TRUE(compiled.isValid());

    const auto topology = graph.describeCompiledTopology(compiled);
    ASSERT_EQ(topology.passOrder.size(), 2u);
    EXPECT_EQ(topology.passOrder[0].pass, writer);
    EXPECT_EQ(topology.passOrder[0].name, "writer");
    EXPECT_EQ(topology.passOrder[0].kind, ERGPassKind::Raster);
    EXPECT_EQ(topology.passOrder[0].orderIndex, 0u);
    EXPECT_EQ(topology.passOrder[1].pass, reader);
    EXPECT_EQ(topology.passOrder[1].name, "reader");
    EXPECT_EQ(topology.passOrder[1].kind, ERGPassKind::Compute);
    EXPECT_EQ(topology.passOrder[1].orderIndex, 1u);

    ASSERT_EQ(topology.dependencies.size(), 1u);
    EXPECT_EQ(topology.dependencies[0].from, writer);
    EXPECT_EQ(topology.dependencies[0].to, reader);
    EXPECT_EQ(topology.dependencies[0].fromName, "writer");
    EXPECT_EQ(topology.dependencies[0].toName, "reader");
}

TEST(RenderGraphCoreTest, CompileIncludesExplicitPassDependency)
{
    RenderGraph graph;
    const auto producer = graph.addPass("producer", [](RGPassBuilder&) {});
    const auto consumer = graph.addPass("consumer", [producer](RGPassBuilder& pass) {
        pass.dependsOn(producer);
    });

    const auto compiled = graph.compile();
    ASSERT_TRUE(compiled.isValid());
    EXPECT_NE(std::find(compiled.dependencies.begin(), compiled.dependencies.end(),
                        RGDependencyEdge{producer, consumer}),
              compiled.dependencies.end());
    ASSERT_EQ(compiled.order.size(), 2u);
    EXPECT_EQ(compiled.order[0], producer);
    EXPECT_EQ(compiled.order[1], consumer);
}

TEST(RenderGraphCoreTest, CompileRejectsReadBeforeWriteForTransientTexture)
{
    RenderGraph graph;
    const auto  texture = graph.createTexture(RGTextureDesc{
         .label  = "ao",
         .format = EFormat::R8_UNORM,
         .extent = Extent3D{640, 480, 1},
         .usage  = EImageUsage::Sampled | EImageUsage::ColorAttachment,
    });

   (void)graph.addPass("consumer", [&](RGPassBuilder& pass) {
        pass.read(texture);
    });

    const auto compiled = graph.compile();
    ASSERT_FALSE(compiled.isValid());
    ASSERT_EQ(compiled.issues.size(), 1u);
    EXPECT_EQ(compiled.issues[0].kind, RGCompileIssue::EKind::ReadBeforeWrite);
}

TEST(RenderGraphCoreTest, CompileAllowsImportedTextureReadWithoutPriorWriter)
{
    RenderGraph graph;
    const auto  imported = graph.importTexture(withTestBacking(RGImportedTextureDesc{
         .desc = RGTextureDesc{
             .label = "swapchain",
         },
         .importDesc = ImportedImageDesc{
             .label        = "swapchain",
             .format       = EFormat::B8G8R8A8_UNORM,
             .usage        = EImageUsage::ColorAttachment | EImageUsage::Sampled,
             .extent       = Extent3D{1280, 720, 1},
         },
    }));

    const auto consumer = graph.addPass("consumer", [&](RGPassBuilder& pass) {
        pass.read(imported);
    });

    const auto compiled = graph.compile();
    ASSERT_TRUE(compiled.isValid());
    ASSERT_EQ(compiled.order.size(), 1u);
    EXPECT_EQ(compiled.order[0], consumer);
}

TEST(RenderGraphCoreTest, PassContextResolvesDeclaredResources)
{
    RenderGraph graph;
    const auto  texture = graph.createTexture(RGTextureDesc{
         .label  = "luminance",
         .format = EFormat::R32_SFLOAT,
         .extent = Extent3D{256, 256, 1},
         .usage  = EImageUsage::Sampled | EImageUsage::ColorAttachment,
    });
    const auto passHandle = graph.addPass("reader", [&](RGPassBuilder& pass) {
        pass.read(texture);
    });

    auto context = graph.createPassContext(passHandle);
    ASSERT_TRUE(context.has_value());
    EXPECT_EQ(context->getPass().name, "reader");
    EXPECT_EQ(context->getTextureDesc(texture).label, "luminance");
}

TEST(RenderGraphCoreTest, CompileRejectsTextureUsageMismatch)
{
    RenderGraph graph;
    const auto  texture = graph.createTexture(RGTextureDesc{
         .label  = "not-sampled",
         .format = EFormat::R8G8B8A8_UNORM,
         .extent = Extent3D{64, 64, 1},
         .usage  = EImageUsage::ColorAttachment,
    });

   (void)graph.addPass("reader", [&](RGPassBuilder& pass) {
        pass.read(texture);
    });

    const auto compiled = graph.compile();
    ASSERT_FALSE(compiled.isValid());
    ASSERT_EQ(compiled.issues.size(), 1u);
    EXPECT_EQ(compiled.issues[0].kind, RGCompileIssue::EKind::InvalidUsage);
}

TEST(RenderGraphCoreTest, DebugDumpIncludesPassOrderDependenciesAndIssues)
{
    RenderGraph graph;
    const auto  texture = graph.createTexture(RGTextureDesc{
         .label  = "ao",
         .format = EFormat::R8_UNORM,
         .extent = Extent3D{64, 64, 1},
         .usage  = EImageUsage::ColorAttachment,
    });

   (void)graph.addPass("consumer", [&](RGPassBuilder& pass) {
        pass.read(texture);
    });

    const auto dump = graph.debugDump(graph.compile());
    EXPECT_NE(dump.find("passes(1)"), std::string::npos);
    EXPECT_NE(dump.find("consumer"), std::string::npos);
    EXPECT_NE(dump.find("passPlans("), std::string::npos);
    EXPECT_NE(dump.find("kind=Compute"), std::string::npos);
    EXPECT_NE(dump.find("    textureStates("), std::string::npos);
    EXPECT_NE(dump.find("issues(1)"), std::string::npos);
    EXPECT_NE(dump.find("InvalidUsage"), std::string::npos);
}

TEST(RenderGraphCoreTest, CompileInfersCopyPassKindForTransferOnlyPass)
{
    RenderGraph graph;
    auto srcBacking = std::make_shared<TestBuffer>(BufferCreateInfo{
        .label = "readback.src",
        .usage = EBufferUsage::TransferSrc,
        .size = 128,
    });
    auto dstBacking = std::make_shared<TestBuffer>(BufferCreateInfo{
        .label = "readback.dst",
        .usage = EBufferUsage::TransferDst,
        .size = 128,
    });
    const auto src = graph.importBuffer(RGImportedBufferDesc{
        .desc = RGBufferDesc{
            .label = "readback.src",
            .usage = EBufferUsage::TransferSrc,
            .size  = 128,
        },
        .buffer = srcBacking.get(),
    });
    const auto dst = graph.importBuffer(RGImportedBufferDesc{
        .desc = RGBufferDesc{
            .label = "readback.dst",
            .usage = EBufferUsage::TransferDst,
            .size  = 128,
        },
        .buffer = dstBacking.get(),
    });

   (void)graph.addPass("copy", [&](RGPassBuilder& pass) {
        pass.transferSrc(src);
        pass.transferDst(dst);
    });

    const auto compiled = graph.compile();
    ASSERT_TRUE(compiled.isValid());
    ASSERT_EQ(compiled.passPlans.size(), 1u);
    EXPECT_EQ(compiled.passPlans[0].kind, ERGPassKind::Copy);
}

TEST(RenderGraphCoreTest, CompileRejectsCopyPassWithNonTransferUsage)
{
    RenderGraph graph;
    const auto texture = graph.createTexture(RGTextureDesc{
        .label  = "hdr",
        .format = EFormat::R16G16B16A16_SFLOAT,
        .extent = Extent3D{64, 64, 1},
        .usage  = EImageUsage::ColorAttachment | EImageUsage::Sampled,
    });

   (void)graph.addPass("bad-copy", [&](RGPassBuilder& pass) {
        pass.declareCopy();
        pass.read(texture);
    });

    const auto compiled = graph.compile();
    ASSERT_FALSE(compiled.isValid());
    EXPECT_NE(std::find_if(compiled.issues.begin(),
                           compiled.issues.end(),
                           [](const RGCompileIssue& issue) {
                               return issue.kind == RGCompileIssue::EKind::InvalidPassKind;
                           }),
              compiled.issues.end());
}

TEST(RenderGraphCoreTest, CompileStoresDeclaredRasterPlanInCompiledPassPlan)
{
    RenderGraph graph;
    const auto color = graph.createTexture(RGTextureDesc{
        .label  = "lighting",
        .format = EFormat::R16G16B16A16_SFLOAT,
        .extent = Extent3D{320, 180, 1},
        .usage  = EImageUsage::ColorAttachment | EImageUsage::Sampled,
    });
    const auto depth = graph.createTexture(RGTextureDesc{
        .label  = "depth",
        .format = EFormat::D32_SFLOAT,
        .extent = Extent3D{320, 180, 1},
        .usage  = EImageUsage::DepthStencilAttachment,
    });

   (void)graph.addPass("declared-raster", [&](RGPassBuilder& pass) {
        pass.declareRaster({
            .renderArea = Rect2D{.pos = {4, 8}, .extent = {160, 90}},
            .layerCount = 3,
            .colors = {{
                .color       = color,
                .clearValue  = ClearValue(0.25f, 0.5f, 0.75f, 1.0f),
                .loadOp      = EAttachmentLoadOp::Clear,
                .storeOp     = EAttachmentStoreOp::Store,
                .finalLayout = EImageLayout::ShaderReadOnlyOptimal,
            }},
            .depth = RGDepthAttachmentDesc{
                .depth       = depth,
                .loadOp      = EAttachmentLoadOp::Load,
                .storeOp     = EAttachmentStoreOp::Store,
                .finalLayout = EImageLayout::DepthStencilAttachmentOptimal,
            },
        });
    });

    const auto compiled = graph.compile();
    ASSERT_TRUE(compiled.isValid());
    ASSERT_EQ(compiled.passPlans.size(), 1u);
    ASSERT_TRUE(compiled.passPlans[0].rasterPlan.has_value());
    const auto& rasterPlan = *compiled.passPlans[0].rasterPlan;
    EXPECT_EQ(rasterPlan.renderArea.pos.x, 4.0f);
    EXPECT_EQ(rasterPlan.renderArea.pos.y, 8.0f);
    EXPECT_EQ(rasterPlan.renderArea.extent.x, 160.0f);
    EXPECT_EQ(rasterPlan.renderArea.extent.y, 90.0f);
    EXPECT_EQ(rasterPlan.layerCount, 3u);
    ASSERT_EQ(rasterPlan.colors.size(), 1u);
    EXPECT_EQ(rasterPlan.colors[0].color, color);
    EXPECT_EQ(rasterPlan.colors[0].finalLayout, EImageLayout::ShaderReadOnlyOptimal);
    ASSERT_TRUE(rasterPlan.depth.has_value());
    EXPECT_EQ(rasterPlan.depth->depth, depth);
}

TEST(RenderGraphCoreTest, CompileBuildsTransientBufferLifetimeMetadata)
{
    RenderGraph graph;
    const auto transientA = graph.createBuffer(RGBufferDesc{
        .label = "transient.a",
        .usage = EBufferUsage::TransferDst | EBufferUsage::TransferSrc,
        .size  = 128,
    });
    const auto transientB = graph.createBuffer(RGBufferDesc{
        .label = "transient.b",
        .usage = EBufferUsage::StorageBuffer,
        .size  = 256,
    });
    const auto transientUnused = graph.createBuffer(RGBufferDesc{
        .label = "transient.unused",
        .usage = EBufferUsage::StorageBuffer,
        .size  = 64,
    });

    const auto writeA = graph.addPass("write-a", [&](RGPassBuilder& pass) {
        pass.transferDst(transientA);
    });
    const auto readAWriteB = graph.addPass("read-a-write-b", [&](RGPassBuilder& pass) {
        pass.transferSrc(transientA);
        pass.storageWrite(transientB);
    });
    const auto readB = graph.addPass("read-b", [&](RGPassBuilder& pass) {
        pass.storageRead(transientB);
    });

    const auto compiled = graph.compile();
    ASSERT_TRUE(compiled.isValid());
    ASSERT_EQ(compiled.transientBufferLifetimes.size(), 3u);

    const auto findLifetime = [&](RGBufferHandle handle) -> const RGTransientBufferLifetimePlan* {
        const auto it = std::find_if(compiled.transientBufferLifetimes.begin(),
                                     compiled.transientBufferLifetimes.end(),
                                     [handle](const RGTransientBufferLifetimePlan& lifetime) {
                                         return lifetime.buffer == handle;
                                     });
        return it != compiled.transientBufferLifetimes.end() ? &*it : nullptr;
    };

    const auto* lifetimeA = findLifetime(transientA);
    ASSERT_NE(lifetimeA, nullptr);
    EXPECT_TRUE(lifetimeA->isUsed());
    EXPECT_EQ(lifetimeA->firstPass, writeA);
    EXPECT_EQ(lifetimeA->lastPass, readAWriteB);
    EXPECT_EQ(lifetimeA->firstPassIndex, 0u);
    EXPECT_EQ(lifetimeA->lastPassIndex, 1u);

    const auto* lifetimeB = findLifetime(transientB);
    ASSERT_NE(lifetimeB, nullptr);
    EXPECT_TRUE(lifetimeB->isUsed());
    EXPECT_EQ(lifetimeB->firstPass, readAWriteB);
    EXPECT_EQ(lifetimeB->lastPass, readB);
    EXPECT_EQ(lifetimeB->firstPassIndex, 1u);
    EXPECT_EQ(lifetimeB->lastPassIndex, 2u);

    const auto* lifetimeUnused = findLifetime(transientUnused);
    ASSERT_NE(lifetimeUnused, nullptr);
    EXPECT_FALSE(lifetimeUnused->isUsed());

    EXPECT_EQ(compiled.transientBufferDiagnostics.logicalCount, 3u);
    EXPECT_EQ(compiled.transientBufferDiagnostics.logicalBytes, 448u);
    EXPECT_EQ(compiled.transientBufferDiagnostics.usedCount, 2u);
    EXPECT_EQ(compiled.transientBufferDiagnostics.usedBytes, 384u);
    EXPECT_EQ(compiled.transientBufferDiagnostics.unusedCount, 1u);
    EXPECT_EQ(compiled.transientBufferDiagnostics.unusedBytes, 64u);

    const auto dump = graph.debugDump(compiled);
    EXPECT_NE(dump.find("transientBufferLifetimes(3)"), std::string::npos);
    EXPECT_NE(dump.find("transient.unused unused"), std::string::npos);
    EXPECT_NE(dump.find("transientBufferDiagnostics logicalCount=3 logicalBytes=448 "
                        "usedCount=2 usedBytes=384 unusedCount=1 unusedBytes=64"),
              std::string::npos);
    EXPECT_NE(dump.find("physicalSlotCount=2 physicalBytes=384 aliasedBufferCount=0"), std::string::npos);
    EXPECT_NE(dump.find("physicalReuse=compiler-plan"), std::string::npos);
}

TEST(RenderGraphCoreTest, CompileOrdersTransientBufferLifetimesByTopologicalUse)
{
    RenderGraph graph;
    const auto lateCreatedButEarlyUsed = graph.createBuffer(RGBufferDesc{
        .label = "transient.early",
        .usage = EBufferUsage::TransferDst,
        .size  = 32,
    });
    const auto earlyCreatedButLateUsed = graph.createBuffer(RGBufferDesc{
        .label = "transient.late",
        .usage = EBufferUsage::StorageBuffer,
        .size  = 64,
    });
    const auto middleUsed = graph.createBuffer(RGBufferDesc{
        .label = "transient.middle",
        .usage = EBufferUsage::StorageBuffer,
        .size  = 48,
    });

   (void)graph.addPass("write-early", [&](RGPassBuilder& pass) {
        pass.transferDst(lateCreatedButEarlyUsed);
    });
   (void)graph.addPass("write-middle", [&](RGPassBuilder& pass) {
        pass.storageWrite(middleUsed);
    });
   (void)graph.addPass("write-late", [&](RGPassBuilder& pass) {
        pass.storageWrite(earlyCreatedButLateUsed);
    });

    const auto compiled = graph.compile();
    ASSERT_TRUE(compiled.isValid());
    ASSERT_EQ(compiled.transientBufferLifetimes.size(), 3u);

    EXPECT_EQ(compiled.transientBufferLifetimes[0].buffer, lateCreatedButEarlyUsed);
    EXPECT_EQ(compiled.transientBufferLifetimes[0].firstPassIndex, 0u);
    EXPECT_EQ(compiled.transientBufferLifetimes[1].buffer, middleUsed);
    EXPECT_EQ(compiled.transientBufferLifetimes[1].firstPassIndex, 1u);
    EXPECT_EQ(compiled.transientBufferLifetimes[2].buffer, earlyCreatedButLateUsed);
    EXPECT_EQ(compiled.transientBufferLifetimes[2].firstPassIndex, 2u);
}

TEST(RenderGraphCoreTest, CompileTransientBufferLifetimesFollowExplicitDependenciesAndIgnoreNonTransientBuffers)
{
    RenderGraph graph;
    auto importedBacking = std::make_shared<TestBuffer>(BufferCreateInfo{
        .label = "imported.buffer",
        .usage = EBufferUsage::StorageBuffer,
        .size = 64,
    });
    const auto imported = graph.importBuffer(RGImportedBufferDesc{
        .desc = RGBufferDesc{
            .label = "imported.buffer",
            .usage = EBufferUsage::StorageBuffer,
            .size  = 64,
        },
        .buffer       = importedBacking.get(),
        .initialState = BufferResourceState{
            .stages = EPipelineStage::ComputeShader,
            .access = EResourceAccess::ShaderRead,
        },
    });
    const auto branchLeft = graph.createBuffer(RGBufferDesc{
        .label = "transient.branch.left",
        .usage = EBufferUsage::StorageBuffer,
        .size  = 96,
    });
    const auto branchRight = graph.createBuffer(RGBufferDesc{
        .label = "transient.branch.right",
        .usage = EBufferUsage::StorageBuffer,
        .size  = 112,
    });
    const auto optionalUnused = graph.createBuffer(RGBufferDesc{
        .label = "transient.optional.unused",
        .usage = EBufferUsage::StorageBuffer,
        .size  = 24,
    });

    const auto seed = graph.addPass("seed", [&](RGPassBuilder& pass) {
        pass.storageRead(imported);
    });
    const auto rightPass = graph.addPass("branch-right", [&](RGPassBuilder& pass) {
        pass.storageWrite(branchRight);
    });
    const auto leftPass = graph.addPass("branch-left", [&](RGPassBuilder& pass) {
        pass.storageWrite(branchLeft);
        pass.dependsOn(rightPass);
        pass.dependsOn(seed);
    });
    const auto merge = graph.addPass("merge", [&](RGPassBuilder& pass) {
        pass.storageRead(branchLeft);
        pass.storageRead(branchRight);
    });

    const auto compiled = graph.compile();
    ASSERT_TRUE(compiled.isValid());
    ASSERT_EQ(compiled.transientBufferLifetimes.size(), 3u);

    const auto findLifetime = [&](RGBufferHandle handle) -> const RGTransientBufferLifetimePlan* {
        const auto it = std::find_if(compiled.transientBufferLifetimes.begin(),
                                     compiled.transientBufferLifetimes.end(),
                                     [handle](const RGTransientBufferLifetimePlan& lifetime) {
                                         return lifetime.buffer == handle;
                                     });
        return it != compiled.transientBufferLifetimes.end() ? &*it : nullptr;
    };

    const auto* leftLifetime = findLifetime(branchLeft);
    ASSERT_NE(leftLifetime, nullptr);
    EXPECT_EQ(leftLifetime->firstPass, leftPass);
    EXPECT_EQ(leftLifetime->lastPass, merge);
    EXPECT_EQ(leftLifetime->firstPassIndex, 2u);
    EXPECT_EQ(leftLifetime->lastPassIndex, 3u);

    const auto* rightLifetime = findLifetime(branchRight);
    ASSERT_NE(rightLifetime, nullptr);
    EXPECT_EQ(rightLifetime->firstPass, rightPass);
    EXPECT_EQ(rightLifetime->lastPass, merge);
    EXPECT_EQ(rightLifetime->firstPassIndex, 1u);
    EXPECT_EQ(rightLifetime->lastPassIndex, 3u);

    const auto* unusedLifetime = findLifetime(optionalUnused);
    ASSERT_NE(unusedLifetime, nullptr);
    EXPECT_FALSE(unusedLifetime->isUsed());

    EXPECT_EQ(compiled.transientBufferLifetimes[0].buffer, rightLifetime->buffer);
    EXPECT_EQ(compiled.transientBufferLifetimes[1].buffer, leftLifetime->buffer);
    EXPECT_EQ(compiled.transientBufferLifetimes[2].buffer, unusedLifetime->buffer);
}

TEST(RenderGraphCoreTest, CompileAllocatesDeterministicTransientBufferSlots)
{
    RenderGraph graph;
    const auto first = graph.createBuffer(RGBufferDesc{
        .label     = "transient.first",
        .usage     = EBufferUsage::TransferDst,
        .size      = 32,
        .alignment = 16,
    });
    const auto second = graph.createBuffer(RGBufferDesc{
        .label       = "transient.second",
        .usage       = EBufferUsage::TransferDst,
        .size        = 128,
        .memoryUsage = EMemoryUsage::Auto,
        .alignment   = 64,
    });
    const auto third = graph.createBuffer(RGBufferDesc{
        .label       = "transient.third",
        .usage       = EBufferUsage::StorageBuffer,
        .size        = 64,
        .memoryUsage = EMemoryUsage::Auto,
        .alignment   = 32,
    });

   (void)graph.addPass("write-first", [&](RGPassBuilder& pass) {
        pass.transferDst(first);
    });
    (void)graph.addPass("write-second", [&](RGPassBuilder& pass) {
        pass.transferDst(second);
    });
    (void)graph.addPass("write-third", [&](RGPassBuilder& pass) {
        pass.storageWrite(third);
    });

    const auto compiled = graph.compile();
    ASSERT_TRUE(compiled.isValid());
    ASSERT_EQ(compiled.transientBufferSlots.size(), 1u);
    ASSERT_EQ(compiled.transientBufferAssignments.size(), 3u);

    const auto& slot = compiled.transientBufferSlots.front();
    EXPECT_EQ(slot.slotIndex, 0u);
    EXPECT_EQ(slot.desc.size, 128u);
    EXPECT_EQ(slot.desc.alignment, 64u);
    EXPECT_EQ(slot.desc.usage, EBufferUsage::TransferDst | EBufferUsage::StorageBuffer);
    ASSERT_EQ(slot.buffers.size(), 3u);
    EXPECT_EQ(slot.buffers[0], first);
    EXPECT_EQ(slot.buffers[1], second);
    EXPECT_EQ(slot.buffers[2], third);

    EXPECT_EQ(compiled.transientBufferAssignments[0].buffer, first);
    EXPECT_EQ(compiled.transientBufferAssignments[0].slotIndex, 0u);
    EXPECT_EQ(compiled.transientBufferAssignments[1].buffer, second);
    EXPECT_EQ(compiled.transientBufferAssignments[1].slotIndex, 0u);
    EXPECT_EQ(compiled.transientBufferAssignments[2].buffer, third);
    EXPECT_EQ(compiled.transientBufferAssignments[2].slotIndex, 0u);

    EXPECT_EQ(compiled.transientBufferDiagnostics.physicalSlotCount, 1u);
    EXPECT_EQ(compiled.transientBufferDiagnostics.physicalBytes, 128u);
    EXPECT_EQ(compiled.transientBufferDiagnostics.aliasedBufferCount, 2u);
    EXPECT_EQ(compiled.transientBufferDiagnostics.aliasBoundaryCount, 2u);
    EXPECT_NEAR(compiled.transientBufferDiagnostics.reuseRatio, 2.0 / 3.0, 0.0001);
    ASSERT_EQ(compiled.transientBufferAliasBoundaries.size(), 2u);
    EXPECT_EQ(compiled.transientBufferAliasBoundaries[0].previousBuffer, first);
    EXPECT_EQ(compiled.transientBufferAliasBoundaries[0].nextBuffer, second);
    EXPECT_EQ(compiled.transientBufferAliasBoundaries[1].previousBuffer, second);
    EXPECT_EQ(compiled.transientBufferAliasBoundaries[1].nextBuffer, third);
}

TEST(RenderGraphCoreTest, CompileDoesNotAliasOverlappingOrIncompatibleTransientBuffers)
{
    RenderGraph graph;
    const auto overlapA = graph.createBuffer(RGBufferDesc{
        .label       = "transient.overlap.a",
        .usage       = EBufferUsage::StorageBuffer,
        .size        = 64,
        .memoryUsage = EMemoryUsage::GpuOnly,
    });
    const auto overlapB = graph.createBuffer(RGBufferDesc{
        .label       = "transient.overlap.b",
        .usage       = EBufferUsage::StorageBuffer,
        .size        = 96,
        .memoryUsage = EMemoryUsage::GpuOnly,
    });
    const auto incompatible = graph.createBuffer(RGBufferDesc{
        .label       = "transient.incompatible",
        .usage       = EBufferUsage::StorageBuffer,
        .size        = 48,
        .memoryUsage = EMemoryUsage::CpuToGpu,
    });
    auto importedBacking = std::make_shared<TestBuffer>(BufferCreateInfo{
        .label = "imported.buffer",
        .usage = EBufferUsage::StorageBuffer,
        .size = 64,
        .memoryUsage = EMemoryUsage::GpuOnly,
    });
    const auto imported = graph.importBuffer(RGImportedBufferDesc{
        .desc = RGBufferDesc{
            .label       = "imported.buffer",
            .usage       = EBufferUsage::StorageBuffer,
            .size        = 64,
            .memoryUsage = EMemoryUsage::GpuOnly,
        },
        .buffer       = importedBacking.get(),
        .initialState = BufferResourceState{
            .stages = EPipelineStage::ComputeShader,
            .access = EResourceAccess::ShaderRead,
        },
    });

    (void)graph.addPass("write-a", [&](RGPassBuilder& pass) {
        pass.storageWrite(overlapA);
    });
    (void)graph.addPass("write-b", [&](RGPassBuilder& pass) {
        pass.storageRead(overlapA);
        pass.storageWrite(overlapB);
    });
    (void)graph.addPass("read-b", [&](RGPassBuilder& pass) {
        pass.storageRead(overlapB);
    });
    (void)graph.addPass("write-incompatible", [&](RGPassBuilder& pass) {
        pass.storageWrite(incompatible);
        pass.storageRead(imported);
    });

    const auto compiled = graph.compile();
    ASSERT_TRUE(compiled.isValid());
    ASSERT_EQ(compiled.transientBufferAssignments.size(), 3u);
    ASSERT_EQ(compiled.transientBufferSlots.size(), 3u);

    const auto findAssignment = [&](RGBufferHandle handle) {
        return std::find_if(compiled.transientBufferAssignments.begin(),
                            compiled.transientBufferAssignments.end(),
                            [handle](const RGTransientBufferAssignment& assignment) {
                                return assignment.buffer == handle;
                            });
    };
    const auto aAssignment = findAssignment(overlapA);
    const auto bAssignment = findAssignment(overlapB);
    const auto incompatibleAssignment = findAssignment(incompatible);
    ASSERT_NE(aAssignment, compiled.transientBufferAssignments.end());
    ASSERT_NE(bAssignment, compiled.transientBufferAssignments.end());
    ASSERT_NE(incompatibleAssignment, compiled.transientBufferAssignments.end());
    EXPECT_NE(aAssignment->slotIndex, bAssignment->slotIndex);
    EXPECT_NE(aAssignment->slotIndex, incompatibleAssignment->slotIndex);
    EXPECT_NE(bAssignment->slotIndex, incompatibleAssignment->slotIndex);

    EXPECT_EQ(compiled.transientBufferDiagnostics.physicalSlotCount, 3u);
    EXPECT_EQ(compiled.transientBufferDiagnostics.aliasedBufferCount, 0u);
}

TEST(RenderGraphCoreTest, CompileBuildsImportedFinalizePlans)
{
    RenderGraph graph;

    auto sharedImage = std::make_shared<TestImage>(ImageCreateInfo{
        .label         = "swapchain",
        .format        = EFormat::B8G8R8A8_UNORM,
        .extent        = {.width = 1280, .height = 720, .depth = 1},
        .usage         = EImageUsage::ColorAttachment | EImageUsage::TransferDst,
        .initialLayout = EImageLayout::Undefined,
    });
    auto sharedView = std::make_shared<TestImageView>(sharedImage, ImageViewCreateInfo{
        .label       = "swapchain.view",
        .aspectFlags = EImageAspect::Color,
        .levelCount  = 1,
        .layerCount  = 1,
    });
    TestBuffer readbackBuffer(BufferCreateInfo{
        .label = "readback.dst",
        .usage = EBufferUsage::TransferDst,
        .size  = 512,
    });

    const auto importedTexture = graph.importTexture(RGImportedTextureDesc{
        .desc = RGTextureDesc{
            .label  = "swapchain",
            .format = EFormat::B8G8R8A8_UNORM,
            .extent = Extent3D{1280, 720, 1},
            .usage  = EImageUsage::ColorAttachment | EImageUsage::TransferDst,
        },
        .importDesc = ImportedImageDesc{
            .label         = "swapchain",
            .nativeHandle  = static_cast<void*>(sharedImage->getHandle()),
            .format        = EFormat::B8G8R8A8_UNORM,
            .usage         = EImageUsage::ColorAttachment | EImageUsage::TransferDst,
            .extent        = Extent3D{1280, 720, 1},
            .initialLayout = EImageLayout::Undefined,
            .finalLayout   = EImageLayout::PresentSrcKHR,
        },
        .resource = makeTestImageResource(sharedImage, sharedView),
    });
    const auto importedBuffer = graph.importBuffer(RGImportedBufferDesc{
        .desc = RGBufferDesc{
            .label = "readback.dst",
            .usage = EBufferUsage::TransferDst,
            .size  = 512,
        },
        .buffer = &readbackBuffer,
        .initialState = BufferResourceState{
            .stages = EPipelineStage::Transfer,
            .access = EResourceAccess::TransferWrite,
            .size   = 512,
        },
        .finalState = BufferResourceState{
            .stages = EPipelineStage::Host,
            .access = EResourceAccess::HostRead,
            .size   = 512,
        },
    });

    (void)graph.addPass(
        "copy-to-imported",
        [&](RGPassBuilder& pass) {
            pass.transferDst(importedTexture);
            pass.transferDst(importedBuffer);
        },
        [](RGRenderContext&) {});

    const auto compiled = graph.compile();
    ASSERT_TRUE(compiled.isValid());
    ASSERT_EQ(compiled.importedTextureFinalizes.size(), 1u);
    EXPECT_EQ(compiled.importedTextureFinalizes[0].texture, importedTexture);
    EXPECT_EQ(compiled.importedTextureFinalizes[0].finalLayout, EImageLayout::PresentSrcKHR);
    ASSERT_EQ(compiled.importedBufferFinalizes.size(), 1u);
    EXPECT_EQ(compiled.importedBufferFinalizes[0].buffer, importedBuffer);
    EXPECT_EQ(compiled.importedBufferFinalizes[0].finalState.stages, EPipelineStage::Host);
    EXPECT_EQ(compiled.importedBufferFinalizes[0].finalState.access, EResourceAccess::HostRead);
}

TEST(RenderGraphCoreTest, CompileBuildsBufferAndDepthStatePlans)
{
    RenderGraph graph;
    const auto depth = graph.createTexture(RGTextureDesc{
        .label  = "depth",
        .format = EFormat::D32_SFLOAT,
        .extent = Extent3D{320, 240, 1},
        .usage  = EImageUsage::DepthStencilAttachment,
    });
    const auto storage = graph.createBuffer(RGBufferDesc{
        .label = "culling.output",
        .usage = EBufferUsage::StorageBuffer,
        .size  = 256,
    });

    (void)graph.addPass("depth-prepass", [&](RGPassBuilder& pass) {
        pass.useDepthAttachment(depth);
        pass.storageWrite(storage);
    });

    const auto compiled = graph.compile();
    ASSERT_TRUE(compiled.isValid());
    const auto textureStates = collectTextureStatePlans(compiled);
    ASSERT_EQ(textureStates.size(), 1u);
    EXPECT_EQ(textureStates[0].layout, EImageLayout::DepthStencilAttachmentOptimal);
    const auto bufferStates = collectBufferStatePlans(compiled);
    ASSERT_EQ(bufferStates.size(), 1u);
    EXPECT_EQ(bufferStates[0].requiredState.access, EResourceAccess::ShaderWrite);
    EXPECT_EQ(bufferStates[0].requiredState.size, 256u);
}

TEST(RenderGraphCoreTest, ReadOnlyDepthDoesNotBecomeTheDepthWriter)
{
    RenderGraph graph;
    const auto depth = graph.createTexture(RGTextureDesc{
        .label  = "depth",
        .format = EFormat::D32_SFLOAT,
        .extent = Extent3D{64, 64, 1},
        .usage  = EImageUsage::DepthStencilAttachment | EImageUsage::Sampled,
    });

    const auto writer = graph.addPass("write-depth", [&](RGPassBuilder& pass) {
        pass.useDepthAttachment(depth);
    }, [](RGRenderContext&) {});
    const auto reader = graph.addPass("test-depth", [&](RGPassBuilder& pass) {
        pass.declareRaster({
            .renderArea = {.extent = {64, 64}},
            .depth = RGDepthAttachmentDesc{
                .depth     = depth,
                .bReadOnly = true,
            },
        });
    }, [](RGRenderContext&) {});
    const auto later = graph.addPass("sample-depth", [&](RGPassBuilder& pass) {
        pass.read(depth);
    }, [](RGRenderContext&) {});

    const auto compiled = graph.compile();
    ASSERT_TRUE(compiled.isValid()) << compiled.issues.front().message;

    const RGPass* testPass = graph.getPass(reader);
    ASSERT_NE(testPass, nullptr);
    ASSERT_EQ(testPass->textures.size(), 1u);
    EXPECT_EQ(testPass->textures[0].access, ERGPassResourceAccess::DepthReadOnly);

    const auto hasEdge = [&](RGPassHandle from, RGPassHandle to) {
        return std::find(compiled.dependencies.begin(),
                         compiled.dependencies.end(),
                         RGDependencyEdge{from, to}) != compiled.dependencies.end();
    };
    EXPECT_TRUE(hasEdge(writer, reader));
    EXPECT_TRUE(hasEdge(writer, later));
    EXPECT_FALSE(hasEdge(reader, later));
}

TEST(RenderGraphCoreTest, CompileTracksExplicitUniformAndStorageBufferStates)
{
    RenderGraph graph;
    auto uniformBacking = std::make_shared<TestBuffer>(BufferCreateInfo{
        .label = "frame.uniform",
        .usage = EBufferUsage::UniformBuffer,
        .size = 256,
    });
    const auto uniformBuffer = graph.importBuffer(RGImportedBufferDesc{
        .desc = RGBufferDesc{
            .label = "frame.uniform",
            .usage = EBufferUsage::UniformBuffer,
            .size  = 256,
        },
        .buffer = uniformBacking.get(),
    });
    const auto storageBuffer = graph.createBuffer(RGBufferDesc{
        .label = "cull.storage",
        .usage = EBufferUsage::StorageBuffer,
        .size  = 512,
    });

    (void)graph.addPass("buffer-users", [&](RGPassBuilder& pass) {
        pass.uniformRead(uniformBuffer, {.offset = 32, .size = 64});
        pass.storageWrite(storageBuffer, {.offset = 128, .size = 96});
    });

    const auto compiled = graph.compile();
    ASSERT_TRUE(compiled.isValid());
    const auto bufferStates = collectBufferStatePlans(compiled);
    ASSERT_EQ(bufferStates.size(), 2u);
    EXPECT_EQ(bufferStates[0].requiredState.access, EResourceAccess::ShaderRead);
    EXPECT_EQ(bufferStates[0].requiredState.offset, 32u);
    EXPECT_EQ(bufferStates[0].requiredState.size, 64u);
    EXPECT_EQ(bufferStates[1].requiredState.access, EResourceAccess::ShaderWrite);
    EXPECT_EQ(bufferStates[1].requiredState.offset, 128u);
    EXPECT_EQ(bufferStates[1].requiredState.size, 96u);
}

TEST(RenderGraphCoreTest, CompileUsesImportedViewRangeForTextureStatePlan)
{
    RenderGraph graph;
    const auto  importedFace = graph.importTexture(withTestBacking(
        RGImportedTextureDesc{
             .desc = RGTextureDesc{
                 .label       = "cubemap.face3",
                 .format      = EFormat::R16G16B16A16_SFLOAT,
                 .extent      = Extent3D{128, 128, 1},
                 .mipLevels   = 1,
                 .arrayLayers = 1,
                 .usage       = EImageUsage::ColorAttachment | EImageUsage::Sampled,
             },
             .importDesc = ImportedImageDesc{
                 .label       = "cubemap.face3",
                 .format      = EFormat::R16G16B16A16_SFLOAT,
                 .usage       = EImageUsage::ColorAttachment | EImageUsage::Sampled,
                 .extent      = Extent3D{128, 128, 1},
                 .mipLevels   = 4,
                 .arrayLayers = 6,
             },
        },
        ImageViewCreateInfo{
            .label          = "cubemap.face3.view",
            .viewType       = EImageViewType::View2D,
            .aspectFlags    = EImageAspect::Color,
            .baseMipLevel   = 1,
            .levelCount     = 1,
            .baseArrayLayer = 3,
            .layerCount     = 1,
        }));

    (void)graph.addPass("face-writer", [&](RGPassBuilder& pass) {
        pass.useColorAttachment(importedFace);
    });

    const auto compiled = graph.compile();
    ASSERT_TRUE(compiled.isValid());
    const auto textureStates = collectTextureStatePlans(compiled);
    ASSERT_EQ(textureStates.size(), 1u);
    EXPECT_EQ(textureStates[0].subresourceRange.baseMipLevel, 1u);
    EXPECT_EQ(textureStates[0].subresourceRange.baseArrayLayer, 3u);
    EXPECT_EQ(textureStates[0].subresourceRange.layerCount, 1u);
}

TEST(RenderGraphCoreTest, CompileModelsComputeReadWriteToIndirectReadDependency)
{
    RenderGraph graph;
    const auto commands = graph.createBuffer(RGBufferDesc{
        .label = "shadow.commands",
        .usage = EBufferUsage::StorageBuffer | EBufferUsage::IndirectBuffer,
        .size  = 512,
    });

    const auto cullPass = graph.addPass("cull", [&](RGPassBuilder& pass) {
        pass.storageReadWrite(commands);
    });
    const auto drawPass = graph.addPass("draw", [&](RGPassBuilder& pass) {
        pass.indirectRead(commands);
    });

    const auto compiled = graph.compile();
    ASSERT_TRUE(compiled.isValid());
    const auto bufferStates = collectBufferStatePlans(compiled);
    ASSERT_EQ(bufferStates.size(), 2u);
    EXPECT_EQ(bufferStates[0].requiredState.stages, EPipelineStage::ComputeShader);
    EXPECT_EQ(bufferStates[0].requiredState.access,
              static_cast<EResourceAccess::T>(EResourceAccess::ShaderRead | EResourceAccess::ShaderWrite));
    EXPECT_EQ(bufferStates[1].requiredState.stages, EPipelineStage::DrawIndirect);
    EXPECT_EQ(bufferStates[1].requiredState.access, EResourceAccess::IndirectCommandRead);
    EXPECT_NE(std::find(compiled.dependencies.begin(), compiled.dependencies.end(), RGDependencyEdge{cullPass, drawPass}),
              compiled.dependencies.end());
}

TEST(RenderGraphCoreTest, CompileDoesNotAddDependenciesForNonOverlappingImportedBufferRanges)
{
    RenderGraph graph;
    auto readbackBacking = std::make_shared<TestBuffer>(BufferCreateInfo{
        .label = "readback",
        .usage = EBufferUsage::TransferSrc | EBufferUsage::TransferDst,
        .size = 256,
    });
    const auto readback = graph.importBuffer(RGImportedBufferDesc{
        .desc = RGBufferDesc{
            .label = "readback",
            .usage = EBufferUsage::TransferSrc | EBufferUsage::TransferDst,
            .size  = 256,
        },
        .buffer = readbackBacking.get(),
    });

    const auto writer = graph.addPass("writer-low", [&](RGPassBuilder& pass) {
        pass.transferDst(readback, {.offset = 0, .size = 64});
    });
    const auto reader = graph.addPass("reader-high", [&](RGPassBuilder& pass) {
        pass.transferSrc(readback, {.offset = 128, .size = 64});
    });

    const auto compiled = graph.compile();
    ASSERT_TRUE(compiled.isValid());
    EXPECT_EQ(std::find(compiled.dependencies.begin(), compiled.dependencies.end(), RGDependencyEdge{writer, reader}),
              compiled.dependencies.end());
}

TEST(RenderGraphCoreTest, CompileAddsDependenciesForOverlappingBufferRanges)
{
    RenderGraph graph;
    const auto storage = graph.createBuffer(RGBufferDesc{
        .label = "shared.storage",
        .usage = EBufferUsage::StorageBuffer,
        .size  = 256,
    });

    const auto writer = graph.addPass("writer", [&](RGPassBuilder& pass) {
        pass.storageWrite(storage, {.offset = 32, .size = 96});
    });
    const auto reader = graph.addPass("reader", [&](RGPassBuilder& pass) {
        pass.storageRead(storage, {.offset = 64, .size = 32});
    });

    const auto compiled = graph.compile();
    ASSERT_TRUE(compiled.isValid());
    EXPECT_NE(std::find(compiled.dependencies.begin(), compiled.dependencies.end(), RGDependencyEdge{writer, reader}),
              compiled.dependencies.end());
}

TEST(RenderGraphCoreTest, CompileRejectsIndirectReadWithoutIndirectUsage)
{
    RenderGraph graph;
    auto commandsBacking = std::make_shared<TestBuffer>(BufferCreateInfo{
        .label = "storage-only.commands",
        .usage = EBufferUsage::StorageBuffer,
        .size = 128,
    });
    const auto commands = graph.importBuffer(RGImportedBufferDesc{
        .desc = RGBufferDesc{
            .label = "storage-only.commands",
            .usage = EBufferUsage::StorageBuffer,
            .size  = 128,
        },
        .buffer = commandsBacking.get(),
    });
    (void)graph.addPass("draw", [&](RGPassBuilder& pass) {
        pass.indirectRead(commands);
    });

    const auto compiled = graph.compile();
    ASSERT_FALSE(compiled.isValid());
    ASSERT_EQ(compiled.issues.size(), 1u);
    EXPECT_EQ(compiled.issues.front().kind, RGCompileIssue::EKind::InvalidUsage);
}

TEST(RenderGraphCoreTest, ImportedSubresourceHelperKeepsProvidedViewAndCompileRange)
{
    TestResourceFactory factory;
    auto existingImage = std::make_shared<TestImage>(ImageCreateInfo{
        .label       = "shadow.atlas",
        .format      = EFormat::D32_SFLOAT,
        .extent      = {.width = 512, .height = 512, .depth = 1},
        .mipLevels   = 1,
        .arrayLayers = 7,
        .usage       = EImageUsage::DepthStencilAttachment | EImageUsage::Sampled,
    });
    ImageViewCreateInfo viewDesc{
        .label          = "shadow.directional.view",
        .viewType       = EImageViewType::View2D,
        .aspectFlags    = EImageAspect::Depth,
        .baseMipLevel   = 0,
        .levelCount     = 1,
        .baseArrayLayer = 0,
        .layerCount     = 1,
    };
    auto existingView = factory.createImageView(existingImage, viewDesc);
    const auto createdViewsBeforeSync = factory.createdViews;

    RenderGraph graph;
    const auto shadowDepth = graph.importTexture(makeImportedTextureDesc(
        makeTestImageResource(existingImage),
        existingView,
        "shadow.directional",
        EImageLayout::ShaderReadOnlyOptimal));

    (void)graph.addPass("shadow-consumer", [&](RGPassBuilder& pass) {
        pass.read(shadowDepth);
    });

    const auto compiled = graph.compile();
    ASSERT_TRUE(compiled.isValid());
    const auto textureStates = collectTextureStatePlans(compiled);
    ASSERT_EQ(textureStates.size(), 1u);
    EXPECT_EQ(textureStates[0].subresourceRange.aspectMask, EImageAspect::Depth);
    EXPECT_EQ(textureStates[0].subresourceRange.baseArrayLayer, 0u);
    EXPECT_EQ(textureStates[0].subresourceRange.layerCount, 1u);

    RenderGraphResourceRegistry registry(factory);
    registry.sync(graph);

    const auto* imported = registry.resolveTexture(shadowDepth);
    ASSERT_NE(imported, nullptr);
    EXPECT_EQ(imported->getImage(), existingImage.get());
    EXPECT_EQ(imported->getImageView(), existingView.get());
    EXPECT_EQ(factory.createdViews, createdViewsBeforeSync);
}

TEST(RenderGraphCoreTest, ImportTexturePreservesExplicitSubresourceViewDimensions)
{
    TestResourceFactory factory;
    auto existingImage = std::make_shared<TestImage>(ImageCreateInfo{
        .label       = "shadow.array",
        .format      = EFormat::D32_SFLOAT,
        .extent      = {.width = 1024, .height = 1024, .depth = 1},
        .mipLevels   = 1,
        .arrayLayers = 42,
        .usage       = EImageUsage::DepthStencilAttachment | EImageUsage::Sampled,
    });
    auto existingView = factory.createImageView(existingImage, ImageViewCreateInfo{
        .label          = "shadow.array.slice0",
        .viewType       = EImageViewType::View2D,
        .aspectFlags    = EImageAspect::Depth,
        .baseMipLevel   = 0,
        .levelCount     = 1,
        .baseArrayLayer = 0,
        .layerCount     = 1,
    });

    RenderGraph graph;
    const auto  imported = graph.importTexture(makeImportedTextureDesc(
        makeTestImageResource(existingImage),
        existingView,
        "shadow.array.slice0",
        EImageLayout::ShaderReadOnlyOptimal,
        EImageUsage::DepthStencilAttachment));

    const auto* resource = graph.getTexture(imported);
    ASSERT_NE(resource, nullptr);
    EXPECT_EQ(resource->desc.mipLevels, 1u);
    EXPECT_EQ(resource->desc.arrayLayers, 1u);
    ASSERT_TRUE(resource->imported.has_value());
    ASSERT_TRUE(resource->imported->subresourceRange.has_value());
    EXPECT_EQ(resource->imported->subresourceRange->levelCount, 1u);
    EXPECT_EQ(resource->imported->subresourceRange->layerCount, 1u);
}

TEST(RenderGraphCoreTest, ResourceRegistryCreatesTransientAndImportedResources)
{
    RenderGraph graph;
    const auto transientTexture = graph.createTexture(RGTextureDesc{
        .label  = "gbuffer.normal",
        .format = EFormat::R16G16B16A16_SFLOAT,
        .extent = Extent3D{512, 512, 1},
        .usage  = EImageUsage::ColorAttachment | EImageUsage::Sampled,
    });
    const auto importedTexture = graph.importTexture(withTestBacking(RGImportedTextureDesc{
        .desc = RGTextureDesc{
            .label = "swapchain",
        },
        .importDesc = ImportedImageDesc{
            .label        = "swapchain",
            .format       = EFormat::B8G8R8A8_UNORM,
            .usage        = EImageUsage::ColorAttachment | EImageUsage::Sampled,
            .extent       = Extent3D{512, 512, 1},
        },
    }));
    const auto transientBuffer = graph.createBuffer(RGBufferDesc{
        .label = "lighting.constants",
        .usage = EBufferUsage::StorageBuffer,
        .size  = 1024,
    });
    TestBuffer importedBacking(BufferCreateInfo{
        .label = "external.readback",
        .usage = EBufferUsage::TransferDst,
        .size  = 128,
    });
    const auto importedBuffer = graph.importBuffer(RGImportedBufferDesc{
        .desc = RGBufferDesc{
            .label = "external.readback",
            .usage = EBufferUsage::TransferDst,
            .size  = 128,
        },
        .buffer = &importedBacking,
    });

    TestResourceFactory factory;
    RenderGraphResourceRegistry registry(factory);
    registry.sync(graph);

    ASSERT_NE(registry.resolveTexture(transientTexture), nullptr);
    ASSERT_NE(registry.resolveTexture(importedTexture), nullptr);
    ASSERT_NE(registry.resolveBuffer(transientBuffer), nullptr);
    EXPECT_EQ(registry.resolveBuffer(importedBuffer), &importedBacking);
    EXPECT_EQ(registry.resolveTexture(importedTexture)->getImage(),
              graph.getTexture(importedTexture)->imported->resource->getImage());
    EXPECT_EQ(factory.createdImages, 1u);
    EXPECT_EQ(factory.importedImages, 0u);
    EXPECT_EQ(factory.createdBuffers, 1u);
    EXPECT_EQ(factory.createdViews, 1u);
}

TEST(RenderGraphCoreTest, ResourceRegistryMaterializesOneBufferPerCompiledTransientSlot)
{
    RenderGraph graph;
    const auto first = graph.createBuffer(RGBufferDesc{
        .label = "slot.first",
        .usage = EBufferUsage::StorageBuffer,
        .size  = 64,
    });
    const auto second = graph.createBuffer(RGBufferDesc{
        .label = "slot.second",
        .usage = EBufferUsage::StorageBuffer,
        .size  = 128,
    });
    (void)graph.addPass("write-first", [&](RGPassBuilder& pass) {
        pass.storageWrite(first);
    });
    (void)graph.addPass("write-second", [&](RGPassBuilder& pass) {
        pass.storageWrite(second);
    });

    const auto compiled = graph.compile();
    ASSERT_TRUE(compiled.isValid());
    ASSERT_EQ(compiled.transientBufferSlots.size(), 1u);

    TestResourceFactory factory;
    RenderGraphResourceRegistry registry(factory);
    registry.sync(graph, &compiled);

    ASSERT_NE(registry.resolveBuffer(first), nullptr);
    ASSERT_EQ(registry.resolveBuffer(first), registry.resolveBuffer(second));
    ASSERT_EQ(factory.createdBuffers, 1u);
    ASSERT_EQ(factory.createdBufferDescs.size(), 1u);
    EXPECT_EQ(factory.createdBufferDescs.front().size, 128u);
    EXPECT_EQ(factory.createdBufferDescs.front().usage, EBufferUsage::StorageBuffer);
}

TEST(RenderGraphCoreTest, ResourceRegistryReusesTransientBufferPoolAcrossFramesAndGrowsSafely)
{
    TestResourceFactory factory;
    RenderGraphResourceRegistry registry(factory);

    RenderGraph graphA;
    const auto bufferA = graphA.createBuffer(RGBufferDesc{
        .label       = "pool.a",
        .usage       = EBufferUsage::StorageBuffer,
        .size        = 64,
        .memoryUsage = EMemoryUsage::GpuOnly,
    });
    (void)graphA.addPass("write-a", [&](RGPassBuilder& pass) {
        pass.storageWrite(bufferA);
    });
    const auto compiledA = graphA.compile();
    ASSERT_TRUE(compiledA.isValid());
    registry.sync(graphA, &compiledA);
    auto* firstOwner = registry.resolveBuffer(bufferA);
    ASSERT_NE(firstOwner, nullptr);
    EXPECT_EQ(factory.createdBuffers, 1u);
    EXPECT_EQ(registry.getTransientBufferPoolDiagnostics().lastHitCount, 0u);
    EXPECT_EQ(registry.getTransientBufferPoolDiagnostics().lastMissCount, 1u);

    RenderGraph graphB;
    const auto bufferB = graphB.createBuffer(RGBufferDesc{
        .label       = "pool.b",
        .usage       = EBufferUsage::StorageBuffer,
        .size        = 32,
        .memoryUsage = EMemoryUsage::GpuOnly,
    });
    (void)graphB.addPass("write-b", [&](RGPassBuilder& pass) {
        pass.storageWrite(bufferB);
    });
    const auto compiledB = graphB.compile();
    ASSERT_TRUE(compiledB.isValid());
    registry.sync(graphB, &compiledB);
    EXPECT_EQ(registry.resolveBuffer(bufferB), firstOwner);
    EXPECT_EQ(factory.createdBuffers, 1u);
    EXPECT_EQ(registry.getTransientBufferPoolDiagnostics().lastHitCount, 1u);
    EXPECT_EQ(registry.getTransientBufferPoolDiagnostics().lastMissCount, 0u);

    RenderGraph graphC;
    const auto bufferC = graphC.createBuffer(RGBufferDesc{
        .label       = "pool.c",
        .usage       = EBufferUsage::StorageBuffer,
        .size        = 128,
        .memoryUsage = EMemoryUsage::GpuOnly,
    });
    (void)graphC.addPass("write-c", [&](RGPassBuilder& pass) {
        pass.storageWrite(bufferC);
    });
    const auto compiledC = graphC.compile();
    ASSERT_TRUE(compiledC.isValid());
    registry.sync(graphC, &compiledC);
    auto* grownOwner = registry.resolveBuffer(bufferC);
    ASSERT_NE(grownOwner, nullptr);
    EXPECT_NE(grownOwner, firstOwner);
    EXPECT_EQ(factory.createdBuffers, 2u);
    EXPECT_EQ(registry.getTransientBufferPoolDiagnostics().lastHitCount, 0u);
    EXPECT_EQ(registry.getTransientBufferPoolDiagnostics().lastMissCount, 1u);

    RenderGraph graphD;
    const auto bufferD = graphD.createBuffer(RGBufferDesc{
        .label       = "pool.d",
        .usage       = EBufferUsage::StorageBuffer,
        .size        = 32,
        .memoryUsage = EMemoryUsage::CpuToGpu,
    });
    (void)graphD.addPass("write-d", [&](RGPassBuilder& pass) {
        pass.storageWrite(bufferD);
    });
    const auto compiledD = graphD.compile();
    ASSERT_TRUE(compiledD.isValid());
    registry.sync(graphD, &compiledD);
    EXPECT_NE(registry.resolveBuffer(bufferD), nullptr);
    EXPECT_EQ(factory.createdBuffers, 3u);
    EXPECT_EQ(registry.getTransientBufferPoolDiagnostics().totalHitCount, 1u);
    EXPECT_EQ(registry.getTransientBufferPoolDiagnostics().totalMissCount, 3u);
}

TEST(RenderGraphCoreTest, ResourceRegistryLegacySyncKeepsLogicalTransientBuffersSeparate)
{
    RenderGraph graph;
    const auto first = graph.createBuffer(RGBufferDesc{
        .label = "legacy.first",
        .usage = EBufferUsage::StorageBuffer,
        .size  = 64,
    });
    const auto second = graph.createBuffer(RGBufferDesc{
        .label = "legacy.second",
        .usage = EBufferUsage::StorageBuffer,
        .size  = 64,
    });
    (void)graph.addPass("write-first", [&](RGPassBuilder& pass) {
        pass.storageWrite(first);
    });
    (void)graph.addPass("write-second", [&](RGPassBuilder& pass) {
        pass.storageWrite(second);
    });

    TestResourceFactory factory;
    RenderGraphResourceRegistry registry(factory);
    registry.sync(graph);

    ASSERT_NE(registry.resolveBuffer(first), nullptr);
    ASSERT_NE(registry.resolveBuffer(second), nullptr);
    EXPECT_NE(registry.resolveBuffer(first), registry.resolveBuffer(second));
    EXPECT_EQ(factory.createdBuffers, 2u);
    EXPECT_EQ(registry.getTransientBufferPoolDiagnostics().poolEntryCount, 0u);
}

TEST(RenderGraphCoreTest, ExecutorForcesBarrierAtTransientAliasBoundary)
{
    RenderGraph graph;
    const auto first = graph.createBuffer(RGBufferDesc{
        .label = "alias.first",
        .usage = EBufferUsage::StorageBuffer,
        .size  = 64,
    });
    const auto second = graph.createBuffer(RGBufferDesc{
        .label = "alias.second",
        .usage = EBufferUsage::StorageBuffer,
        .size  = 128,
    });
    (void)graph.addPass("write-first", [&](RGPassBuilder& pass) {
        pass.storageWrite(first);
    });
    (void)graph.addPass("write-second", [&](RGPassBuilder& pass) {
        pass.storageWrite(second);
    });

    const auto compiled = graph.compile();
    ASSERT_TRUE(compiled.isValid());
    ASSERT_EQ(compiled.transientBufferSlots.size(), 1u);
    ASSERT_EQ(compiled.transientBufferAliasBoundaries.size(), 1u);

    TestResourceFactory factory;
    TestCommandBuffer   commandBuffer;
    RenderGraphExecutor executor(factory);
    ASSERT_TRUE(executor.execute(graph, commandBuffer.buffer));

    ASSERT_EQ(commandBuffer.sink.bufferBarriers.size(), 2u);
    EXPECT_EQ(commandBuffer.sink.bufferBarriers[0].size, 64u);
    EXPECT_EQ(commandBuffer.sink.bufferBarriers[1].offset, 0u);
    EXPECT_EQ(commandBuffer.sink.bufferBarriers[1].size, 128u);
}

TEST(RenderGraphCoreTest, ResourceRegistryUsesProvidedImportedImageViewAndRetainsOwner)
{
    TestResourceFactory factory;
    auto existingImage = std::make_shared<TestImage>(ImageCreateInfo{
        .label       = "existing.color",
        .format      = EFormat::R8G8B8A8_UNORM,
        .extent      = {.width = 128, .height = 128, .depth = 1},
        .mipLevels   = 1,
        .arrayLayers = 1,
        .usage       = EImageUsage::ColorAttachment | EImageUsage::Sampled,
    });
    auto existingView = factory.createImageView(existingImage, ImageViewCreateInfo{
        .label       = "existing.color.view",
        .viewType    = EImageViewType::View2D,
        .aspectFlags = EImageAspect::Color,
    });
    const auto createdViewsBeforeSync = factory.createdViews;

    RenderGraphResourceRegistry registry(factory);
    std::weak_ptr<int>          retainedOwner;
    RGTextureHandle             handle{};

    {
        RenderGraph graph;
        auto owner = std::make_shared<int>(7);
        retainedOwner = owner;
        handle = graph.importTexture(RGImportedTextureDesc{
            .desc = RGTextureDesc{
                .label  = "existing.color.import",
                .format = EFormat::R8G8B8A8_UNORM,
                .extent = Extent3D{128, 128, 1},
                .usage  = EImageUsage::ColorAttachment | EImageUsage::Sampled,
            },
            .importDesc = ImportedImageDesc{
                .label        = "existing.color.import",
                .nativeHandle = static_cast<void*>(existingImage->getHandle()),
                .format       = EFormat::R8G8B8A8_UNORM,
                .usage        = EImageUsage::ColorAttachment | EImageUsage::Sampled,
                .extent       = Extent3D{128, 128, 1},
            },
            .resource = makeTestImageResource(existingImage, existingView),
            .retainedResources = {owner},
        });

        registry.sync(graph);
        owner.reset();

        const auto* imported = registry.resolveTexture(handle);
        ASSERT_NE(imported, nullptr);
        EXPECT_EQ(imported->getImage(), existingImage.get());
        EXPECT_EQ(imported->getImageView(), existingView.get());
        EXPECT_FALSE(retainedOwner.expired());
    }

    EXPECT_FALSE(retainedOwner.expired());
    EXPECT_EQ(factory.importedImages, 0u);
    EXPECT_EQ(factory.createdViews, createdViewsBeforeSync);

    registry.clear();
    // clear() hands the retained bundle to the GPU-safe deferred queue instead of
    // releasing it inline, so the owner survives until that queue is flushed.  The
    // queue is a process-wide singleton whose state depends on whichever test ran
    // before this one, so flush it explicitly rather than inheriting that state.
    DeferredDeletionQueue::get().flushAll();
    EXPECT_TRUE(retainedOwner.expired());
}

TEST(RenderGraphCoreTest, ResourceRegistryRefreshesImportedKeepAliveWithoutRecreatingView)
{
    auto& deletionQueue = DeferredDeletionQueue::get();
    deletionQueue.flushAll();
    deletionQueue.init(/*framesInFlight=*/1);

    TestResourceFactory factory;
    RenderGraphResourceRegistry registry(factory);

    auto existingImage = std::make_shared<TestImage>(ImageCreateInfo{
        .label       = "persistent.imported",
        .format      = EFormat::R16G16B16A16_SFLOAT,
        .extent      = {.width = 64, .height = 64, .depth = 1},
        .mipLevels   = 1,
        .arrayLayers = 1,
        .usage       = EImageUsage::ColorAttachment | EImageUsage::Sampled,
    });
    auto existingView = factory.createImageView(existingImage, ImageViewCreateInfo{
        .label       = "persistent.imported.view",
        .viewType    = EImageViewType::View2D,
        .aspectFlags = EImageAspect::Color,
    });
    const auto createdViewsBeforeSync = factory.createdViews;

    std::weak_ptr<int> ownerAWeak;
    {
        RenderGraph graphA;
        auto ownerA = std::make_shared<int>(1);
        ownerAWeak = ownerA;
        (void)graphA.importTexture(RGImportedTextureDesc{
            .desc = RGTextureDesc{
                .label  = "persistent.imported",
                .format = EFormat::R16G16B16A16_SFLOAT,
                .extent = Extent3D{64, 64, 1},
                .usage  = EImageUsage::ColorAttachment | EImageUsage::Sampled,
            },
            .importDesc = ImportedImageDesc{
                .label        = "persistent.imported",
                .nativeHandle = static_cast<void*>(existingImage->getHandle()),
                .format       = EFormat::R16G16B16A16_SFLOAT,
                .usage        = EImageUsage::ColorAttachment | EImageUsage::Sampled,
                .extent       = Extent3D{64, 64, 1},
            },
            .resource = makeTestImageResource(existingImage, existingView),
            .retainedResources = {ownerA},
        });
        registry.sync(graphA);
        ownerA.reset();
    }

    EXPECT_FALSE(ownerAWeak.expired());

    std::weak_ptr<int> ownerBWeak;
    {
        RenderGraph graphB;
        auto ownerB = std::make_shared<int>(2);
        ownerBWeak = ownerB;
        (void)graphB.importTexture(RGImportedTextureDesc{
            .desc = RGTextureDesc{
                .label  = "persistent.imported",
                .format = EFormat::R16G16B16A16_SFLOAT,
                .extent = Extent3D{64, 64, 1},
                .usage  = EImageUsage::ColorAttachment | EImageUsage::Sampled,
            },
            .importDesc = ImportedImageDesc{
                .label        = "persistent.imported",
                .nativeHandle = static_cast<void*>(existingImage->getHandle()),
                .format       = EFormat::R16G16B16A16_SFLOAT,
                .usage        = EImageUsage::ColorAttachment | EImageUsage::Sampled,
                .extent       = Extent3D{64, 64, 1},
            },
            .resource = makeTestImageResource(existingImage, existingView),
            .retainedResources = {ownerB},
        });
        registry.sync(graphB);
        ownerB.reset();
    }

    EXPECT_FALSE(ownerAWeak.expired());
    EXPECT_FALSE(ownerBWeak.expired());
    EXPECT_EQ(factory.importedImages, 0u);
    EXPECT_EQ(factory.createdViews, createdViewsBeforeSync);

    registry.clear();
    EXPECT_FALSE(ownerAWeak.expired());
    EXPECT_FALSE(ownerBWeak.expired());
    deletionQueue.flushAll();
    EXPECT_TRUE(ownerAWeak.expired());
    EXPECT_TRUE(ownerBWeak.expired());
}

TEST(RenderGraphCoreTest, ResourceRegistryDestructorDefersImportedKeepAliveReleaseThroughDeletionQueue)
{
    auto& deletionQueue = DeferredDeletionQueue::get();
    deletionQueue.flushAll();
    deletionQueue.init(/*framesInFlight=*/1);

    TestResourceFactory factory;
    auto existingImage = std::make_shared<TestImage>(ImageCreateInfo{
        .label       = "deferred.imported",
        .format      = EFormat::R16G16B16A16_SFLOAT,
        .extent      = {.width = 64, .height = 64, .depth = 1},
        .mipLevels   = 1,
        .arrayLayers = 1,
        .usage       = EImageUsage::ColorAttachment | EImageUsage::Sampled,
    });
    auto existingView = factory.createImageView(existingImage, ImageViewCreateInfo{
        .label       = "deferred.imported.view",
        .viewType    = EImageViewType::View2D,
        .aspectFlags = EImageAspect::Color,
    });

    std::weak_ptr<int> retainedOwner;
    {
        RenderGraphResourceRegistry registry(factory);
        RenderGraph graph;
        auto owner = std::make_shared<int>(42);
        retainedOwner = owner;
        (void)graph.importTexture(RGImportedTextureDesc{
            .desc = RGTextureDesc{
                .label  = "deferred.imported",
                .format = EFormat::R16G16B16A16_SFLOAT,
                .extent = Extent3D{64, 64, 1},
                .usage  = EImageUsage::ColorAttachment | EImageUsage::Sampled,
            },
            .importDesc = ImportedImageDesc{
                .label        = "deferred.imported",
                .nativeHandle = static_cast<void*>(existingImage->getHandle()),
                .format       = EFormat::R16G16B16A16_SFLOAT,
                .usage        = EImageUsage::ColorAttachment | EImageUsage::Sampled,
                .extent       = Extent3D{64, 64, 1},
            },
            .resource = makeTestImageResource(existingImage, existingView),
            .retainedResources = {owner},
        });

        registry.sync(graph);
        owner.reset();
        EXPECT_FALSE(retainedOwner.expired());
    }

    EXPECT_FALSE(retainedOwner.expired());

    deletionQueue.flushAll();
    EXPECT_TRUE(retainedOwner.expired());
}

TEST(RenderGraphCoreTest, ExecutorClearDefersImportedTextureKeepAliveReleaseThroughDeletionQueue)
{
    auto& deletionQueue = DeferredDeletionQueue::get();
    deletionQueue.flushAll();
    deletionQueue.init(/*framesInFlight=*/1);

    TestResourceFactory factory;
    TestCommandBuffer   cmdBuf;
    RenderGraphExecutor executor(factory);
    auto existingImage = std::make_shared<TestImage>(ImageCreateInfo{
        .label       = "presentation.imported",
        .format      = EFormat::R16G16B16A16_SFLOAT,
        .extent      = {.width = 64, .height = 64, .depth = 1},
        .mipLevels   = 1,
        .arrayLayers = 1,
        .usage       = EImageUsage::ColorAttachment | EImageUsage::Sampled,
    });
    auto existingView = factory.createImageView(existingImage, ImageViewCreateInfo{
        .label       = "presentation.imported.view",
        .viewType    = EImageViewType::View2D,
        .aspectFlags = EImageAspect::Color,
    });

    std::weak_ptr<int> retainedOwner;
    {
        RenderGraph graph;
        auto owner = std::make_shared<int>(99);
        retainedOwner = owner;
        const auto imported = graph.importTexture(RGImportedTextureDesc{
            .desc = RGTextureDesc{
                .label  = "presentation.imported",
                .format = EFormat::R16G16B16A16_SFLOAT,
                .extent = Extent3D{64, 64, 1},
                .usage  = EImageUsage::ColorAttachment | EImageUsage::Sampled,
            },
            .importDesc = ImportedImageDesc{
                .label        = "presentation.imported",
                .nativeHandle = static_cast<void*>(existingImage->getHandle()),
                .format       = EFormat::R16G16B16A16_SFLOAT,
                .usage        = EImageUsage::ColorAttachment | EImageUsage::Sampled,
                .extent       = Extent3D{64, 64, 1},
            },
            .resource = makeTestImageResource(existingImage, existingView),
            .retainedResources = {owner},
        });
        (void)graph.addPass(
            "presentation-reader",
            [=](RGPassBuilder& pass) { pass.read(imported); },
            [](RGRenderContext&) {});

        ASSERT_TRUE(executor.execute(graph, cmdBuf.buffer));
        owner.reset();
        EXPECT_FALSE(retainedOwner.expired());
    }

    executor.clear();
    EXPECT_FALSE(retainedOwner.expired());

    deletionQueue.flushAll();
    EXPECT_TRUE(retainedOwner.expired());
}

TEST(RenderGraphCoreTest, PrepareCapturesExplicitExportedTexturesOnly)
{
    TestResourceFactory factory;
    RenderGraphExecutor executor(factory);
    RenderGraph         graph;

    const auto exported = graph.createTexture(RGTextureDesc{
        .label  = "viewport",
        .format = EFormat::R16G16B16A16_SFLOAT,
        .extent = Extent3D{640, 360, 1},
        .usage  = EImageUsage::ColorAttachment | EImageUsage::Sampled,
    });
    (void)graph.createTexture(RGTextureDesc{
        .label  = "hidden",
        .format = EFormat::R8G8B8A8_UNORM,
        .extent = Extent3D{64, 64, 1},
        .usage  = EImageUsage::ColorAttachment | EImageUsage::Sampled,
    });

    graph.exportTexture(exported, "ViewportColor");

    RGCompiledGraph           compiled;
    RenderGraphExecutionResult result;
    ASSERT_TRUE(executor.prepare(graph, compiled, &result));
    ASSERT_TRUE(compiled.isValid());
    EXPECT_TRUE(result.hasExportedTexture("ViewportColor"));
    EXPECT_NE(result.getExportedTextureShared("ViewportColor"), nullptr);
    EXPECT_EQ(result.getExportedTexture("Missing"), nullptr);
    EXPECT_FALSE(result.hasExportedTexture("hidden"));
}

TEST(RenderGraphCoreTest, ExportedTextureOwnerSurvivesReplacementAcrossPrepare)
{
    TestResourceFactory factory;
    RenderGraphExecutor executor(factory);

    RenderGraph graphA;
    const auto textureA = graphA.createTexture(RGTextureDesc{
        .label  = "viewport.320",
        .format = EFormat::R16G16B16A16_SFLOAT,
        .extent = Extent3D{320, 180, 1},
        .usage  = EImageUsage::ColorAttachment | EImageUsage::Sampled,
    });
    graphA.exportTexture(textureA, "ViewportColor");

    RGCompiledGraph           compiledA;
    RenderGraphExecutionResult resultA;
    ASSERT_TRUE(executor.prepare(graphA, compiledA, &resultA));
    auto firstOwner = resultA.getExportedTextureShared("ViewportColor");
    ASSERT_NE(firstOwner, nullptr);
    EXPECT_EQ(firstOwner->getWidth(), 320u);

    RenderGraph graphB;
    const auto textureB = graphB.createTexture(RGTextureDesc{
        .label  = "viewport.640",
        .format = EFormat::R16G16B16A16_SFLOAT,
        .extent = Extent3D{640, 360, 1},
        .usage  = EImageUsage::ColorAttachment | EImageUsage::Sampled,
    });
    graphB.exportTexture(textureB, "ViewportColor");

    RGCompiledGraph           compiledB;
    RenderGraphExecutionResult resultB;
    ASSERT_TRUE(executor.prepare(graphB, compiledB, &resultB));
    auto secondOwner = resultB.getExportedTextureShared("ViewportColor");
    ASSERT_NE(secondOwner, nullptr);
    EXPECT_EQ(secondOwner->getWidth(), 640u);
    EXPECT_NE(firstOwner.get(), secondOwner.get());
    EXPECT_EQ(firstOwner->getWidth(), 320u);
}

TEST(RenderGraphCoreTest, ResourceRegistryReplacesImportWhenOwnerSwapsBackingImage)
{
    TestResourceFactory factory;
    RenderGraphResourceRegistry registry(factory);

    const auto importHistory = [](RenderGraph& graph) {
        return graph.importTexture(withTestBacking(RGImportedTextureDesc{
            .desc = RGTextureDesc{
                .label  = "history.imported",
                .format = EFormat::R16G16B16A16_SFLOAT,
                .extent = Extent3D{128, 128, 1},
                .usage  = EImageUsage::ColorAttachment | EImageUsage::Sampled,
            },
            .importDesc = ImportedImageDesc{
                .label  = "history.imported",
                .format = EFormat::R16G16B16A16_SFLOAT,
                .usage  = EImageUsage::ColorAttachment | EImageUsage::Sampled,
                .extent = Extent3D{128, 128, 1},
            },
        }));
    };

    RenderGraph graphA;
    const auto  handleA = importHistory(graphA);
    registry.sync(graphA);
    ASSERT_NE(registry.resolveTexture(handleA), nullptr);
    EXPECT_EQ(registry.resolveTexture(handleA)->getImage(), graphA.getTexture(handleA)->imported->resource->getImage());
    EXPECT_EQ(registry.getLastSyncStats().importBound, 1u);

    RenderGraph graphB;
    const auto  handleB = importHistory(graphB);
    registry.sync(graphB);
    ASSERT_NE(registry.resolveTexture(handleB), nullptr);
    EXPECT_EQ(registry.resolveTexture(handleB)->getImage(), graphB.getTexture(handleB)->imported->resource->getImage());
    EXPECT_EQ(registry.getLastSyncStats().importReplaced, 1u);
    EXPECT_EQ(factory.importedImages, 0u);
    EXPECT_EQ(factory.createdViews, 0u);
}

TEST(RenderGraphCoreTest, ImageViewDescKeyIgnoresDebugLabel)
{
    const ImageViewCreateInfo base{
        .label          = "view.a",
        .viewType       = EImageViewType::View2DArray,
        .aspectFlags    = EImageAspect::Color,
        .baseMipLevel   = 1,
        .levelCount     = 2,
        .baseArrayLayer = 3,
        .layerCount     = 4,
    };
    auto relabeled = base;
    relabeled.label = "view.b";

    EXPECT_NE(base.label, relabeled.label);
    EXPECT_TRUE(isSameImageViewDescKey(makeImageViewDescKey(base), makeImageViewDescKey(relabeled)));
    EXPECT_FALSE(isSameImageViewCreateInfo(base, relabeled));
}

TEST(RenderGraphCoreTest, ResourceRegistryReplacesImportOnlyWhenOwnerViewChanges)
{
    render_graph_trace::setEnabled(true);

    TestResourceFactory         factory;
    RenderGraphResourceRegistry registry(factory, "trace.view");
    std::shared_ptr<IImage>     image = std::make_shared<TestImage>(ImageCreateInfo{
            .label       = "history.face",
            .format      = EFormat::R16G16B16A16_SFLOAT,
            .extent      = {.width = 128, .height = 128, .depth = 1},
            .mipLevels   = 4,
            .arrayLayers = 6,
            .usage       = EImageUsage::ColorAttachment | EImageUsage::Sampled,
    });
    const auto makeFaceView = [&](uint32_t baseMipLevel) -> std::shared_ptr<IImageView> {
        return std::make_shared<TestImageView>(image, ImageViewCreateInfo{
            .label          = "history.face.view",
            .viewType       = EImageViewType::View2D,
            .aspectFlags    = EImageAspect::Color,
            .baseMipLevel   = baseMipLevel,
            .levelCount     = 1,
            .baseArrayLayer = 5,
            .layerCount     = 1,
        });
    };
    const auto owner     = makeTestImageResource(image);
    const auto syncFrame = [&](const std::shared_ptr<IImageView>& view) {
        RenderGraph graph;
        (void)graph.importTexture(makeImportedTextureDesc(owner, view, "history.face", EImageLayout::ShaderReadOnlyOptimal));
        registry.sync(graph);
    };

    const auto viewA = makeFaceView(2);
    syncFrame(viewA);
    EXPECT_EQ(registry.getLastSyncStats().importBound, 1u);

    syncFrame(viewA);
    EXPECT_FALSE(registry.getLastSyncStats().hasChurn());
    EXPECT_EQ(registry.getLastSyncStats().importRebound, 1u);

    syncFrame(makeFaceView(3));
    EXPECT_EQ(registry.getLastSyncStats().importReplaced, 1u);
    ASSERT_EQ(registry.getLastSyncEvents().size(), 1u);
    const auto& replaced = registry.getLastSyncEvents()[0];
    EXPECT_NE(replaced.changes & ERGImportChange::View, 0u);
    EXPECT_EQ(replaced.changes & ERGImportChange::Image, 0u);
    EXPECT_EQ(factory.createdViews, 0u);

    render_graph_trace::setEnabled(false);
}

TEST(RenderGraphCoreTest, ResourceRegistryTraceSeparatesKeepAliveRefreshFromBufferReplacement)
{
    auto& deletionQueue = DeferredDeletionQueue::get();
    deletionQueue.flushAll();
    deletionQueue.init(/*framesInFlight=*/1);
    render_graph_trace::setEnabled(true);

    TestResourceFactory         factory;
    RenderGraphResourceRegistry registry(factory, "trace.buffers");
    const BufferCreateInfo      bufferInfo{.label = "trace.ssbo", .usage = EBufferUsage::StorageBuffer, .size = 256};
    auto                        bufferA = std::make_shared<TestBuffer>(bufferInfo);
    auto                        bufferB = std::make_shared<TestBuffer>(bufferInfo);

    const auto syncFrame = [&](const std::shared_ptr<TestBuffer>& buffer, const std::shared_ptr<int>& owner) {
        RenderGraph graph;
        (void)graph.importBuffer(RGImportedBufferDesc{
            .desc              = RGBufferDesc{.label = "trace.ssbo", .usage = EBufferUsage::StorageBuffer, .size = 256},
            .buffer            = buffer.get(),
            .retainedResources = {RetainedResource{owner}},
        });
        registry.sync(graph);
    };

    auto ownerA = std::make_shared<int>(1);
    syncFrame(bufferA, ownerA);
    EXPECT_EQ(registry.getLastSyncStats().importBound, 1u);

    syncFrame(bufferA, ownerA);
    EXPECT_FALSE(registry.getLastSyncStats().hasChurn());
    EXPECT_EQ(registry.getLastSyncStats().importRebound, 1u);
    EXPECT_TRUE(registry.getLastSyncEvents().empty());

    syncFrame(bufferA, std::make_shared<int>(2));
    EXPECT_EQ(registry.getLastSyncStats().retainedRefreshed, 1u);
    EXPECT_EQ(registry.getLastSyncStats().importReplaced, 0u);
    ASSERT_EQ(registry.getLastSyncEvents().size(), 1u);
    EXPECT_EQ(registry.getLastSyncEvents()[0].kind, ERGRegistryEvent::RetainedRefreshed);
    EXPECT_EQ(registry.getLastSyncEvents()[0].changes, static_cast<uint32_t>(ERGImportChange::Retained));

    syncFrame(bufferB, ownerA);
    EXPECT_EQ(registry.getLastSyncStats().importReplaced, 1u);
    ASSERT_EQ(registry.getLastSyncEvents().size(), 1u);
    const auto& replaced = registry.getLastSyncEvents()[0];
    EXPECT_EQ(replaced.kind, ERGRegistryEvent::ImportReplaced);
    EXPECT_NE(replaced.changes & ERGImportChange::Buffer, 0u);
    EXPECT_EQ(replaced.changes & ERGImportChange::Desc, 0u);
    EXPECT_FALSE(replaced.bRegistryOwnsGpuObject);
    EXPECT_EQ(replaced.label, "trace.ssbo");

    render_graph_trace::setEnabled(false);
    registry.clear();
    deletionQueue.flushAll();
}

TEST(RenderGraphCoreTest, ResourceRegistryTraceReportsWrapperCloneAsReboundNotReplacement)
{
    render_graph_trace::setEnabled(true);

    TestResourceFactory         factory;
    RenderGraphResourceRegistry registry(factory, "trace.wrapper");
    auto image = std::make_shared<TestImage>(ImageCreateInfo{
        .label       = "trace.target",
        .format      = EFormat::R16G16B16A16_SFLOAT,
        .extent      = {.width = 64, .height = 64, .depth = 1},
        .mipLevels   = 1,
        .arrayLayers = 1,
        .usage       = EImageUsage::ColorAttachment | EImageUsage::Sampled,
    });
    auto view = factory.createImageView(image, ImageViewCreateInfo{
        .label       = "trace.target.view",
        .viewType    = EImageViewType::View2D,
        .aspectFlags = EImageAspect::Color,
    });

    const auto syncFrame = [&] {
        RenderGraph graph;
        (void)graph.importTexture(RGImportedTextureDesc{
            .desc = RGTextureDesc{
                .label  = "trace.target",
                .format = EFormat::R16G16B16A16_SFLOAT,
                .extent = Extent3D{64, 64, 1},
                .usage  = EImageUsage::ColorAttachment | EImageUsage::Sampled,
            },
            .importDesc = ImportedImageDesc{
                .label        = "trace.target",
                .nativeHandle = static_cast<void*>(image->getHandle()),
                .format       = EFormat::R16G16B16A16_SFLOAT,
                .usage        = EImageUsage::ColorAttachment | EImageUsage::Sampled,
                .extent       = Extent3D{64, 64, 1},
            },
            .resource = makeTestImageResource(image, view),
        });
        registry.sync(graph);
    };

    syncFrame();
    ASSERT_EQ(registry.getLastSyncEvents().size(), 1u);
    EXPECT_EQ(registry.getLastSyncEvents()[0].kind, ERGRegistryEvent::ImportBound);
    EXPECT_FALSE(registry.getLastSyncEvents()[0].bRegistryOwnsGpuObject);

    syncFrame();
    EXPECT_FALSE(registry.getLastSyncStats().hasChurn());
    EXPECT_EQ(registry.getLastSyncStats().importRebound, 1u);

    render_graph_trace::setEnabled(false);
}

TEST(RenderGraphCoreTest, ResourceRegistryKeepsImportBindingsWhenAnEarlierImportIsInserted)
{
    TestResourceFactory         factory;
    RenderGraphResourceRegistry registry(factory);
    const auto shadow   = makeOwnedTestTexture("owner.shadow");
    const auto history  = makeOwnedTestTexture("owner.history");
    const auto inserted = makeOwnedTestTexture("owner.inserted");

    {
        RenderGraph graph;
        (void)importOwnedTestTexture(graph, shadow, "owner.shadow");
        (void)importOwnedTestTexture(graph, history, "owner.history");
        registry.sync(graph);
        EXPECT_EQ(registry.getLastSyncStats().importBound, 2u);
    }

    RenderGraph graph;
    const auto  insertedHandle = importOwnedTestTexture(graph, inserted, "owner.inserted");
    const auto  shadowHandle   = importOwnedTestTexture(graph, shadow, "owner.shadow");
    const auto  historyHandle  = importOwnedTestTexture(graph, history, "owner.history");
    registry.sync(graph);

    EXPECT_EQ(registry.getLastSyncStats().importReplaced, 0u);
    EXPECT_EQ(registry.getLastSyncStats().importBound, 1u);
    EXPECT_EQ(registry.getLastSyncStats().importRebound, 2u);
    EXPECT_EQ(registry.resolveTexture(insertedHandle)->getImage(), inserted->getImage());
    EXPECT_EQ(registry.resolveTexture(shadowHandle)->getImage(), shadow->getImage());
    EXPECT_EQ(registry.resolveTexture(historyHandle)->getImage(), history->getImage());
}

TEST(RenderGraphCoreTest, ResourceRegistryKeepsSameLabelImportsDistinctAcrossScopes)
{
    TestResourceFactory         factory;
    RenderGraphResourceRegistry registry(factory);
    const auto viewOneHistory = makeOwnedTestTexture("view1.history");
    const auto viewTwoHistory = makeOwnedTestTexture("view2.history");

    const auto importInScope = [](RenderGraph& graph, uint64_t scope, const std::shared_ptr<ImageResource>& resource) {
        const RGImportScope importScope(graph, scope);
        return importOwnedTestTexture(graph, resource, "View.History");
    };

    {
        RenderGraph graph;
        const auto  first  = importInScope(graph, 1, viewOneHistory);
        const auto  second = importInScope(graph, 2, viewTwoHistory);
        EXPECT_EQ(graph.getImportScope(), 0u);
        EXPECT_EQ(graph.getTexture(first)->importKey, (RGImportKey{.label = "View.History", .scope = 1}));
        EXPECT_EQ(graph.getTexture(second)->importKey, (RGImportKey{.label = "View.History", .scope = 2}));
        registry.sync(graph);
        EXPECT_EQ(registry.getLastSyncStats().importBound, 2u);
    }

    RenderGraph graph;
    const auto  second = importInScope(graph, 2, viewTwoHistory);
    const auto  first  = importInScope(graph, 1, viewOneHistory);
    registry.sync(graph);
    EXPECT_FALSE(registry.getLastSyncStats().hasChurn());
    EXPECT_EQ(registry.getLastSyncStats().importRebound, 2u);
    EXPECT_EQ(registry.resolveTexture(first)->getImage(), viewOneHistory->getImage());
    EXPECT_EQ(registry.resolveTexture(second)->getImage(), viewTwoHistory->getImage());
}

TEST(RenderGraphCoreTest, ResourceRegistryEvictsIdleTransientTexturesAfterSyncLimit)
{
    auto& deletionQueue = DeferredDeletionQueue::get();
    deletionQueue.flushAll();
    deletionQueue.init(/*framesInFlight=*/1);

    TestResourceFactory         factory;
    RenderGraphResourceRegistry registry(factory);
    const auto syncScratch = [&](uint32_t width) {
        RenderGraph graph;
        (void)graph.createTexture(RGTextureDesc{
            .label  = "scratch",
            .format = EFormat::R16G16B16A16_SFLOAT,
            .extent = Extent3D{width, width, 1},
            .usage  = EImageUsage::ColorAttachment | EImageUsage::Sampled,
        });
        registry.sync(graph);
    };

    syncScratch(256);
    EXPECT_EQ(registry.getTransientTexturePoolSize(), 1u);
    for (uint64_t idleSyncs = 1; idleSyncs <= RenderGraphResourceRegistry::kTransientTextureIdleSyncLimit; ++idleSyncs) {
        syncScratch(512);
        EXPECT_EQ(registry.getTransientTexturePoolSize(), 2u) << "idle syncs: " << idleSyncs;
    }
    syncScratch(512);
    EXPECT_EQ(registry.getTransientTexturePoolSize(), 1u);
    EXPECT_EQ(factory.createdImages, 2u);

    registry.clear();
    deletionQueue.flushAll();
}

TEST(RenderGraphCoreTest, ResourceRegistryClaimsKeptTransientsBeforeAcquiringNewOnes)
{
    TestResourceFactory         factory;
    RenderGraphResourceRegistry registry(factory);
    const auto declare = [](RenderGraph& graph, std::string label, uint32_t width) {
        return graph.createTexture(RGTextureDesc{
            .label  = std::move(label),
            .format = EFormat::R16G16B16A16_SFLOAT,
            .extent = Extent3D{width, width, 1},
            .usage  = EImageUsage::ColorAttachment | EImageUsage::Sampled,
        });
    };

    {
        RenderGraph graph;
        (void)declare(graph, "a", 256);
        (void)declare(graph, "b", 512);
        registry.sync(graph);
    }

    // Handle 0 changes desc to match the pool entry handle 1 keeps.
    RenderGraph graph;
    const auto  changed = declare(graph, "a", 512);
    const auto  kept    = declare(graph, "b", 512);
    registry.sync(graph);
    ASSERT_NE(registry.resolveTexture(changed), nullptr);
    ASSERT_NE(registry.resolveTexture(kept), nullptr);
    EXPECT_NE(registry.resolveTexture(changed)->getImage(), registry.resolveTexture(kept)->getImage());
}

TEST(RenderGraphCoreTest, ResourceRegistryRecordsEventsOnlyWhileTraceEnabled)
{
    render_graph_trace::setEnabled(false);

    TestResourceFactory         factory;
    RenderGraphResourceRegistry registry(factory);
    auto buffer = std::make_shared<TestBuffer>(BufferCreateInfo{.label = "quiet", .usage = EBufferUsage::StorageBuffer, .size = 64});

    RenderGraph graph;
    (void)graph.importBuffer(RGImportedBufferDesc{
        .desc   = RGBufferDesc{.label = "quiet", .usage = EBufferUsage::StorageBuffer, .size = 64},
        .buffer = buffer.get(),
    });
    registry.sync(graph);

    EXPECT_EQ(registry.getLastSyncStats().importBound, 1u);
    EXPECT_TRUE(registry.getLastSyncEvents().empty());
}

TEST(RenderGraphCoreTest, DebugDumpListsImportedResourcesWithBackingIdentity)
{
    auto image = std::make_shared<TestImage>(ImageCreateInfo{
        .label       = "dump.target",
        .format      = EFormat::R16G16B16A16_SFLOAT,
        .extent      = {.width = 32, .height = 32, .depth = 1},
        .mipLevels   = 1,
        .arrayLayers = 1,
        .usage       = EImageUsage::ColorAttachment | EImageUsage::Sampled,
    });
    auto buffer = std::make_shared<TestBuffer>(BufferCreateInfo{.label = "dump.ssbo", .usage = EBufferUsage::StorageBuffer, .size = 128});

    RenderGraph graph;
    const auto  texture = graph.importTexture(RGImportedTextureDesc{
         .desc = RGTextureDesc{
             .label  = "dump.target",
             .format = EFormat::R16G16B16A16_SFLOAT,
             .extent = Extent3D{32, 32, 1},
             .usage  = EImageUsage::ColorAttachment | EImageUsage::Sampled,
        },
         .importDesc = ImportedImageDesc{
             .label        = "dump.target",
             .nativeHandle = static_cast<void*>(image->getHandle()),
             .format       = EFormat::R16G16B16A16_SFLOAT,
             .usage        = EImageUsage::ColorAttachment | EImageUsage::Sampled,
             .extent       = Extent3D{32, 32, 1},
        },
         .resource = makeTestImageResource(image),
    });
    const auto* view = graph.getTexture(texture)->imported->resource->getImageView();
    const auto  ssbo = graph.importBuffer(RGImportedBufferDesc{
         .desc   = RGBufferDesc{.label = "dump.ssbo", .usage = EBufferUsage::StorageBuffer, .size = 128},
         .buffer = buffer.get(),
    });
   (void)graph.addPass("dump.pass", [texture, ssbo](RGPassBuilder& pass) {
        pass.read(texture);
        pass.storageRead(ssbo);
    });

    const auto dump = graph.debugDump(graph.compile());
    EXPECT_NE(dump.find("imports(2)"), std::string::npos);
    EXPECT_NE(dump.find("texture[0] dump.target"), std::string::npos);
    EXPECT_NE(dump.find("scope=0"), std::string::npos);
    std::ostringstream backing;
    backing << "image=" << static_cast<const void*>(image.get()) << " view=" << static_cast<const void*>(view);
    EXPECT_NE(dump.find(backing.str()), std::string::npos);
    EXPECT_NE(dump.find("buffer[0] dump.ssbo"), std::string::npos);
}

TEST(RenderGraphCoreTest, ResourceRegistryKeepsSharedImportedTextureWhenOnlyLayoutContractChanges)
{
    TestResourceFactory factory;
    RenderGraphResourceRegistry registry(factory);

    auto image = factory.createImage(ImageCreateInfo{
        .label         = "shared.imported.layout.test",
        .format        = EFormat::B8G8R8A8_UNORM,
        .extent        = {.width = 256, .height = 144, .depth = 1},
        .mipLevels     = 1,
        .arrayLayers   = 1,
        .usage         = EImageUsage::ColorAttachment | EImageUsage::Sampled,
        .initialLayout = EImageLayout::Undefined,
    });
    const auto sharedResource = makeTestImageResource(image);

    RenderGraph graphA;
    const auto importedHandle = graphA.importTexture(RGImportedTextureDesc{
        .desc = RGTextureDesc{
            .label  = "shared.imported.layout.test",
            .format = EFormat::B8G8R8A8_UNORM,
            .extent = Extent3D{256, 144, 1},
            .usage  = EImageUsage::ColorAttachment | EImageUsage::Sampled,
        },
        .importDesc = ImportedImageDesc{
            .label         = "shared.imported.layout.test",
            .nativeHandle  = static_cast<void*>(image->getHandle()),
            .format        = EFormat::B8G8R8A8_UNORM,
            .usage         = EImageUsage::ColorAttachment | EImageUsage::Sampled,
            .extent        = Extent3D{256, 144, 1},
            .initialLayout = EImageLayout::Undefined,
            .finalLayout   = EImageLayout::ColorAttachmentOptimal,
        },
        .resource = sharedResource,
    });

    registry.sync(graphA);
    auto firstResource = registry.resolveTextureShared(importedHandle);
    ASSERT_NE(firstResource, nullptr);
    EXPECT_EQ(factory.importedImages, 0u);
    EXPECT_EQ(factory.createdViews, 0u);

    RenderGraph graphB;
    (void)graphB.importTexture(RGImportedTextureDesc{
        .desc = RGTextureDesc{
            .label  = "shared.imported.layout.test",
            .format = EFormat::B8G8R8A8_UNORM,
            .extent = Extent3D{256, 144, 1},
            .usage  = EImageUsage::ColorAttachment | EImageUsage::Sampled,
        },
        .importDesc = ImportedImageDesc{
            .label         = "shared.imported.layout.test",
            .nativeHandle  = static_cast<void*>(image->getHandle()),
            .format        = EFormat::B8G8R8A8_UNORM,
            .usage         = EImageUsage::ColorAttachment | EImageUsage::Sampled,
            .extent        = Extent3D{256, 144, 1},
            .initialLayout = EImageLayout::PresentSrcKHR,
            .finalLayout   = EImageLayout::PresentSrcKHR,
        },
        .resource = sharedResource,
    });

    registry.sync(graphB);
    auto secondResource = registry.resolveTextureShared(importedHandle);
    ASSERT_NE(secondResource, nullptr);
    EXPECT_EQ(factory.importedImages, 0u);
    EXPECT_EQ(factory.createdViews, 0u);
    EXPECT_EQ(secondResource, firstResource);
}

TEST(RenderGraphCoreTest, ImageViewDoesNotOwnImageLifetime)
{
    TestResourceFactory factory;
    auto image = std::make_shared<TestImage>(ImageCreateInfo{
        .label       = "ownership.test",
        .format      = EFormat::R8G8B8A8_UNORM,
        .extent      = {.width = 32, .height = 32, .depth = 1},
        .mipLevels   = 1,
        .arrayLayers = 1,
        .usage       = EImageUsage::Sampled,
    });
    ASSERT_EQ(image.use_count(), 1);

    auto view = factory.createImageView(image, ImageViewCreateInfo{
        .label       = "ownership.test.view",
        .viewType    = EImageViewType::View2D,
        .aspectFlags = EImageAspect::Color,
    });

    ASSERT_NE(view, nullptr);
    EXPECT_EQ(view->getImage(), image.get());
    EXPECT_EQ(image.use_count(), 1);
}

TEST(RenderGraphCoreTest, ImageResourceDestroysViewBeforeImage)
{
    std::vector<std::string> destructionOrder;

    {
        auto image = std::make_shared<TrackedImage>(&destructionOrder);
        auto view  = std::make_shared<TrackedImageView>(image.get(), &destructionOrder);

        auto renderImage         = std::make_shared<ImageResource>();
        renderImage->label       = "ordered.render.image";
        renderImage->image       = std::move(image);
        renderImage->defaultView = std::move(view);
    }

    ASSERT_EQ(destructionOrder.size(), 2u);
    EXPECT_EQ(destructionOrder[0], "view");
    EXPECT_EQ(destructionOrder[1], "image");
}

TEST(RenderGraphCoreTest, AttachmentImageSpecRetainsSharedOwnersAndSubresourceRange)
{
    TestResourceFactory factory;
    auto image = factory.createImage(ImageCreateInfo{
        .label       = "AttachmentImage",
        .format      = EFormat::R16G16B16A16_SFLOAT,
        .extent      = {.width = 64, .height = 64, .depth = 1},
        .mipLevels   = 4,
        .arrayLayers = 6,
        .usage       = EImageUsage::ColorAttachment | EImageUsage::Sampled,
        .initialLayout = EImageLayout::ShaderReadOnlyOptimal,
    });
    auto view = factory.createImageView(image, ImageViewCreateInfo{
        .label          = "AttachmentView",
        .viewType       = EImageViewType::View2DArray,
        .aspectFlags    = EImageAspect::Color,
        .baseMipLevel   = 2,
        .levelCount     = 1,
        .baseArrayLayer = 3,
        .layerCount     = 2,
    });

    const auto spec = makeRenderAttachment(
        view.get(),
        EAttachmentLoadOp::Load,
        EAttachmentStoreOp::Store,
        EImageLayout::ColorAttachmentOptimal,
        EImageLayout::ShaderReadOnlyOptimal);

    ASSERT_EQ(spec.image, image.get());
    ASSERT_EQ(spec.imageView, view.get());
    ASSERT_TRUE(spec.bHasSubresourceRange);
    EXPECT_EQ(spec.subresourceAspectMask, EImageAspect::Color);
    EXPECT_EQ(spec.subresourceBaseMipLevel, 2u);
    EXPECT_EQ(spec.subresourceLevelCount, 1u);
    EXPECT_EQ(spec.subresourceBaseArrayLayer, 3u);
    EXPECT_EQ(spec.subresourceLayerCount, 2u);
}

TEST(RenderGraphCoreTest, ImportTextureNormalizesSharedImageBackedDescriptors)
{
    RenderGraph graph;
    auto image = std::make_shared<TestImage>(ImageCreateInfo{
        .label       = "normalized.import",
        .format      = EFormat::R16G16B16A16_SFLOAT,
        .extent      = {.width = 96, .height = 48, .depth = 1},
        .mipLevels   = 5,
        .arrayLayers = 6,
        .usage       = EImageUsage::ColorAttachment | EImageUsage::Sampled,
        .initialLayout = EImageLayout::ShaderReadOnlyOptimal,
    });

    const auto handle = graph.importTexture(RGImportedTextureDesc{
        .desc = RGTextureDesc{
            .label = "normalized.import",
        },
        .importDesc = ImportedImageDesc{
            .label       = "normalized.import",
            .finalLayout = EImageLayout::ShaderReadOnlyOptimal,
        },
        .resource = makeTestImageResource(image),
    });

    const auto* resource = graph.getTexture(handle);
    ASSERT_NE(resource, nullptr);
    ASSERT_TRUE(resource->imported.has_value());
    EXPECT_EQ(resource->desc.format, EFormat::R16G16B16A16_SFLOAT);
    EXPECT_EQ(resource->desc.extent.width, 96u);
    EXPECT_EQ(resource->desc.extent.height, 48u);
    EXPECT_EQ(resource->desc.mipLevels, 5u);
    EXPECT_EQ(resource->desc.arrayLayers, 6u);
    EXPECT_EQ(resource->desc.usage, static_cast<EImageUsage::T>(EImageUsage::ColorAttachment | EImageUsage::Sampled));
    EXPECT_EQ(resource->imported->importDesc.nativeHandle, static_cast<void*>(image->getHandle()));
    EXPECT_EQ(resource->imported->importDesc.format, image->getFormat());
    EXPECT_EQ(resource->imported->importDesc.usage, image->getUsage());
    EXPECT_EQ(resource->imported->importDesc.extent.width, image->getWidth());
    EXPECT_EQ(resource->imported->importDesc.extent.height, image->getHeight());
    EXPECT_EQ(resource->imported->importDesc.mipLevels, image->getMipLevels());
    EXPECT_EQ(resource->imported->importDesc.arrayLayers, image->getArrayLayers());
}

TEST(RenderGraphCoreTest, ImportTextureAllowsSharedImageUsageSubset)
{
    RenderGraph graph;
    auto image = std::make_shared<TestImage>(ImageCreateInfo{
        .label         = "subset.import",
        .format        = EFormat::B8G8R8A8_UNORM,
        .extent        = {.width = 128, .height = 64, .depth = 1},
        .mipLevels     = 1,
        .arrayLayers   = 1,
        .usage         = EImageUsage::ColorAttachment | EImageUsage::Sampled,
        .initialLayout = EImageLayout::ColorAttachmentOptimal,
    });

    const auto handle = graph.importTexture(RGImportedTextureDesc{
        .desc = RGTextureDesc{
            .label  = "subset.import",
            .format = EFormat::B8G8R8A8_UNORM,
            .extent = Extent3D{128, 64, 1},
            .usage  = EImageUsage::ColorAttachment,
        },
        .importDesc = ImportedImageDesc{
            .label         = "subset.import",
            .nativeHandle  = static_cast<void*>(image->getHandle()),
            .format        = EFormat::B8G8R8A8_UNORM,
            .usage         = EImageUsage::ColorAttachment,
            .extent        = Extent3D{128, 64, 1},
            .initialLayout = EImageLayout::ColorAttachmentOptimal,
            .finalLayout   = EImageLayout::PresentSrcKHR,
        },
        .resource = makeTestImageResource(image),
    });

    const auto* resource = graph.getTexture(handle);
    ASSERT_NE(resource, nullptr);
    ASSERT_TRUE(resource->imported.has_value());
    EXPECT_EQ(resource->desc.usage, EImageUsage::ColorAttachment);
    EXPECT_EQ(resource->imported->importDesc.usage, static_cast<EImageUsage::T>(EImageUsage::ColorAttachment | EImageUsage::Sampled));
}

TEST(RenderGraphCoreTest, ExecutorRunsPassesInCompiledOrderAndResolvesResources)
{
    TestResourceFactory      factory;
    TestCommandBuffer        cmdBuf;
    RenderGraphExecutor      executor(factory);
    RenderGraph              graph;
    std::vector<std::string> executionOrder;

    const auto texture = graph.createTexture(RGTextureDesc{
        .label  = "hdr",
        .format = EFormat::R16G16B16A16_SFLOAT,
        .extent = Extent3D{1280, 720, 1},
        .usage  = EImageUsage::ColorAttachment | EImageUsage::Sampled,
    });
    const auto buffer = graph.createBuffer(RGBufferDesc{
        .label = "frame.storage",
        .usage = EBufferUsage::StorageBuffer,
        .size  = 512,
    });

    (void)graph.addPass(
        "writer",
        [&](RGPassBuilder& pass) {
            pass.useColorAttachment(texture);
            pass.storageWrite(buffer);
        },
        [&](RGRenderContext& ctx) {
            executionOrder.push_back(ctx.getPass().name);
            EXPECT_EQ(&ctx.getCommandBuffer(), &cmdBuf.buffer);
            ASSERT_NE(ctx.resolveTexture(texture), nullptr);
            ASSERT_NE(ctx.resolveBuffer(buffer), nullptr);
            EXPECT_EQ(ctx.getTextureDesc(texture).label, "hdr");
        });

    (void)graph.addPass(
        "reader",
        [&](RGPassBuilder& pass) {
            pass.read(texture);
            pass.storageRead(buffer);
        },
        [&](RGRenderContext& ctx) {
            executionOrder.push_back(ctx.getPass().name);
            ASSERT_NE(ctx.resolveTexture(texture), nullptr);
            ASSERT_NE(ctx.resolveBuffer(buffer), nullptr);
            EXPECT_EQ(ctx.getBufferDesc(buffer).label, "frame.storage");
        });

    RGCompiledGraph compiled;
    ASSERT_TRUE(executor.execute(graph, cmdBuf.buffer, &compiled));
    ASSERT_TRUE(compiled.isValid());
    EXPECT_EQ(executionOrder, (std::vector<std::string>{"writer", "reader"}));
    ASSERT_EQ(cmdBuf.sink.transitions.size(), 2u);
    EXPECT_EQ(cmdBuf.sink.transitions[0].oldLayout, EImageLayout::Undefined);
    EXPECT_EQ(cmdBuf.sink.transitions[0].newLayout, EImageLayout::ColorAttachmentOptimal);
    EXPECT_EQ(cmdBuf.sink.transitions[1].oldLayout, EImageLayout::ColorAttachmentOptimal);
    EXPECT_EQ(cmdBuf.sink.transitions[1].newLayout, EImageLayout::ShaderReadOnlyOptimal);
    ASSERT_EQ(cmdBuf.sink.bufferBarriers.size(), 2u);
    EXPECT_EQ(cmdBuf.sink.bufferBarriers[0].srcStage, EPipelineStage::None);
    EXPECT_EQ(cmdBuf.sink.bufferBarriers[0].dstStage, EPipelineStage::AllCommands);
    EXPECT_EQ(cmdBuf.sink.bufferBarriers[0].srcAccess, EResourceAccess::None);
    EXPECT_EQ(cmdBuf.sink.bufferBarriers[0].dstAccess, EResourceAccess::ShaderWrite);
    EXPECT_EQ(cmdBuf.sink.bufferBarriers[0].size, 512u);
    EXPECT_EQ(cmdBuf.sink.bufferBarriers[1].srcAccess, EResourceAccess::ShaderWrite);
    EXPECT_EQ(cmdBuf.sink.bufferBarriers[1].dstAccess, EResourceAccess::ShaderRead);
    EXPECT_EQ(factory.createdImages, 1u);
    EXPECT_EQ(factory.createdViews, 1u);
    EXPECT_EQ(factory.createdBuffers, 1u);
}

TEST(RenderGraphCoreTest, RenderContextReportsDeclaredTextureAndBufferUsage)
{
    TestResourceFactory factory;
    TestCommandBuffer   cmdBuf;
    RenderGraphExecutor executor(factory);
    RenderGraph         graph;
    TestBuffer          dstBacking(BufferCreateInfo{
        .label = "dst",
        .usage = EBufferUsage::TransferDst,
        .size  = 64,
    });

    const auto declared = graph.importTexture(withTestBacking(RGImportedTextureDesc{
        .desc = RGTextureDesc{
            .label  = "declared",
            .format = EFormat::R8_UNORM,
            .extent = Extent3D{32, 32, 1},
            .usage  = EImageUsage::ColorAttachment | EImageUsage::Sampled,
        },
        .importDesc = ImportedImageDesc{
            .label  = "declared",
            .format = EFormat::R8_UNORM,
            .usage  = EImageUsage::ColorAttachment | EImageUsage::Sampled,
            .extent = Extent3D{32, 32, 1},
        },
    }));
    const auto undeclared = graph.importTexture(withTestBacking(RGImportedTextureDesc{
        .desc = RGTextureDesc{
            .label  = "undeclared",
            .format = EFormat::R8_UNORM,
            .extent = Extent3D{32, 32, 1},
            .usage  = EImageUsage::ColorAttachment | EImageUsage::Sampled,
        },
        .importDesc = ImportedImageDesc{
            .label  = "undeclared",
            .format = EFormat::R8_UNORM,
            .usage  = EImageUsage::ColorAttachment | EImageUsage::Sampled,
            .extent = Extent3D{32, 32, 1},
        },
    }));
    const auto dstBuffer = graph.importBuffer(RGImportedBufferDesc{
        .desc = RGBufferDesc{
            .label = "dst",
            .usage = EBufferUsage::TransferDst,
            .size  = 64,
        },
        .buffer = &dstBacking,
    });

    (void)graph.addPass(
        "reader",
        [&](RGPassBuilder& pass) {
            pass.read(declared);
            pass.transferDst(dstBuffer);
        },
        [&](RGRenderContext& ctx) {
            EXPECT_TRUE(ctx.hasDeclaredTextureUsage(declared));
            EXPECT_FALSE(ctx.hasDeclaredTextureUsage(undeclared));
            EXPECT_TRUE(ctx.hasDeclaredTextureAccess(declared, ERGPassResourceAccess::Read));
            EXPECT_FALSE(ctx.hasDeclaredTextureAccess(declared, ERGPassResourceAccess::TransferSrc));
            EXPECT_TRUE(ctx.hasDeclaredBufferUsage(dstBuffer));
            EXPECT_TRUE(ctx.hasDeclaredBufferAccess(dstBuffer, ERGBufferAccess::TransferWrite));
            EXPECT_FALSE(ctx.hasDeclaredBufferAccess(dstBuffer, ERGBufferAccess::StorageWrite));
        });

    ASSERT_TRUE(executor.execute(graph, cmdBuf.buffer));
}

TEST(RenderGraphCoreTest, RenderContextReportsTransferAccessRequirements)
{
    TestResourceFactory factory;
    TestCommandBuffer   cmdBuf;
    RenderGraphExecutor executor(factory);
    RenderGraph         graph;
    TestBuffer          srcBacking(BufferCreateInfo{
        .label = "src",
        .usage = EBufferUsage::TransferSrc | EBufferUsage::StorageBuffer,
        .size  = 64,
    });
    TestBuffer          dstBacking(BufferCreateInfo{
        .label = "dst",
        .usage = EBufferUsage::TransferDst | EBufferUsage::StorageBuffer,
        .size  = 64,
    });

    const auto src = graph.importBuffer(RGImportedBufferDesc{
        .desc = RGBufferDesc{
            .label = "src",
            .usage = EBufferUsage::TransferSrc | EBufferUsage::StorageBuffer,
            .size  = 64,
        },
        .buffer = &srcBacking,
    });
    const auto dst = graph.importBuffer(RGImportedBufferDesc{
        .desc = RGBufferDesc{
            .label = "dst",
            .usage = EBufferUsage::TransferDst | EBufferUsage::StorageBuffer,
            .size  = 64,
        },
        .buffer = &dstBacking,
    });

    (void)graph.addPass(
        "copy",
        [&](RGPassBuilder& pass) {
            pass.transferSrc(src);
            pass.transferDst(dst);
        },
        [&](RGRenderContext& ctx) {
            EXPECT_TRUE(ctx.hasDeclaredBufferAccess(src, ERGBufferAccess::TransferRead));
            EXPECT_TRUE(ctx.hasDeclaredBufferAccess(dst, ERGBufferAccess::TransferWrite));
            EXPECT_FALSE(ctx.hasDeclaredBufferAccess(src, ERGBufferAccess::StorageRead));
            ctx.copyBuffer(src, dst, 64);
        });

    ASSERT_TRUE(executor.execute(graph, cmdBuf.buffer));
}

TEST(RenderGraphCoreTest, ExecutorCanBeginDeclaredRasterRenderingFromCompiledPassPlan)
{
    TestResourceFactory factory;
    RenderGraphExecutor executor(factory);
    RenderGraph graph;

    const auto color = graph.createTexture(RGTextureDesc{
        .label  = "hdr",
        .format = EFormat::R16G16B16A16_SFLOAT,
        .extent = Extent3D{256, 128, 1},
        .usage  = EImageUsage::ColorAttachment | EImageUsage::Sampled,
    });
    const auto depth = graph.createTexture(RGTextureDesc{
        .label  = "depth",
        .format = EFormat::D32_SFLOAT,
        .extent = Extent3D{256, 128, 1},
        .usage  = EImageUsage::DepthStencilAttachment,
    });

    (void)graph.addPass(
        "declared-raster",
        [&](RGPassBuilder& pass) {
            pass.declareRaster({
                .renderArea = Rect2D{.pos = {0, 0}, .extent = {256, 128}},
                .layerCount = 1,
                .colors = {{
                    .color       = color,
                    .clearValue  = ClearValue::black(),
                    .loadOp      = EAttachmentLoadOp::Clear,
                    .storeOp     = EAttachmentStoreOp::Store,
                    .finalLayout = EImageLayout::ShaderReadOnlyOptimal,
                }},
                .depth = RGDepthAttachmentDesc{
                    .depth       = depth,
                    .clearValue  = ClearValue(1.0f, 0),
                    .loadOp      = EAttachmentLoadOp::Clear,
                    .storeOp     = EAttachmentStoreOp::Store,
                    .finalLayout = EImageLayout::DepthStencilAttachmentOptimal,
                },
            });
        },
        [](RGRenderContext& ctx) {
            ctx.beginDeclaredRasterRendering();
            ctx.endRendering();
        });

    TestCommandBuffer cmdBuf;
    ASSERT_TRUE(executor.execute(graph, cmdBuf.buffer));
    EXPECT_EQ(cmdBuf.sink.beginRenderingCount, 1u);
    EXPECT_EQ(cmdBuf.sink.endRenderingCount, 1u);
    EXPECT_TRUE(cmdBuf.sink.lastBeginRenderingHadDepth);
    EXPECT_EQ(cmdBuf.sink.lastDepthFinalLayout, EImageLayout::DepthStencilAttachmentOptimal);
}

TEST(RenderGraphCoreTest, ExecutorExposesTypedRasterExecutionParamsFromCompiledPlan)
{
    TestResourceFactory factory;
    RenderGraphExecutor executor(factory);
    RenderGraph graph;

    const auto color = graph.createTexture(RGTextureDesc{
        .label  = "hdr",
        .format = EFormat::R16G16B16A16_SFLOAT,
        .extent = Extent3D{512, 256, 1},
        .usage  = EImageUsage::ColorAttachment | EImageUsage::Sampled,
    });
    const auto depth = graph.createTexture(RGTextureDesc{
        .label  = "depth",
        .format = EFormat::D32_SFLOAT,
        .extent = Extent3D{512, 256, 1},
        .usage  = EImageUsage::DepthStencilAttachment,
    });

    bool seenParams = false;

    (void)graph.addPass(
        "typed-raster-params",
        [&](RGPassBuilder& pass) {
            pass.declareRaster({
                .renderArea = Rect2D{.pos = {12, 24}, .extent = {320, 200}},
                .layerCount = 2,
                .colors = {{
                    .color       = color,
                    .clearValue  = ClearValue(0.1f, 0.2f, 0.3f, 1.0f),
                    .loadOp      = EAttachmentLoadOp::Clear,
                    .storeOp     = EAttachmentStoreOp::Store,
                    .finalLayout = EImageLayout::ShaderReadOnlyOptimal,
                }},
                .depth = RGDepthAttachmentDesc{
                    .depth       = depth,
                    .clearValue  = ClearValue(1.0f, 0),
                    .loadOp      = EAttachmentLoadOp::Load,
                    .storeOp     = EAttachmentStoreOp::Store,
                    .finalLayout = EImageLayout::DepthStencilAttachmentOptimal,
                },
            });
        },
        [&](RGRenderContext& ctx) {
            const auto params = ctx.getRasterPassExecutionParams();
            EXPECT_EQ(params.getRenderExtent().width, 320u);
            EXPECT_EQ(params.getRenderExtent().height, 200u);
            EXPECT_EQ(params.rasterPlan.layerCount, 2u);
            EXPECT_EQ(params.getColorAttachment().color, color);
            EXPECT_EQ(params.getColorAttachment().finalLayout, EImageLayout::ShaderReadOnlyOptimal);
            EXPECT_EQ(params.getDepthAttachment().depth, depth);
            seenParams = true;
        });

    TestCommandBuffer cmdBuf;
    ASSERT_TRUE(executor.execute(graph, cmdBuf.buffer));
    EXPECT_TRUE(seenParams);
}

TEST(RenderGraphCoreTest, ExecutorRejectsInvalidGraphWithoutRunningPasses)
{
    TestResourceFactory factory;
    TestCommandBuffer   cmdBuf;
    RenderGraphExecutor executor(factory);
    RenderGraph         graph;
    bool                executed = false;

    const auto texture = graph.createTexture(RGTextureDesc{
        .label  = "ao",
        .format = EFormat::R8_UNORM,
        .extent = Extent3D{640, 480, 1},
        .usage  = EImageUsage::Sampled | EImageUsage::ColorAttachment,
    });

    (void)graph.addPass(
        "consumer",
        [&](RGPassBuilder& pass) {
            pass.read(texture);
        },
        [&](RGRenderContext&) {
            executed = true;
        });

    RGCompiledGraph compiled;
    EXPECT_FALSE(executor.execute(graph, cmdBuf.buffer, &compiled));
    EXPECT_FALSE(compiled.isValid());
    EXPECT_FALSE(executed);
    EXPECT_EQ(factory.createdImages, 0u);
    EXPECT_EQ(factory.createdBuffers, 0u);
}

TEST(RenderGraphCoreTest, ExecutorSeedsImportedBufferBarrierFromDeclaredInitialState)
{
    TestResourceFactory factory;
    TestCommandBuffer   cmdBuf;
    RenderGraphExecutor executor(factory);
    RenderGraph         graph;
    TestBuffer          uniformBuffer(BufferCreateInfo{
        .label = "frame.uniform",
        .usage = EBufferUsage::UniformBuffer,
        .size  = 256,
    });

    const auto imported = graph.importBuffer(RGImportedBufferDesc{
        .desc = RGBufferDesc{
            .label = "frame.uniform",
            .usage = EBufferUsage::UniformBuffer,
            .size  = 256,
        },
        .buffer = &uniformBuffer,
        .initialState = BufferResourceState{
            .stages = EPipelineStage::Host,
            .access = EResourceAccess::HostWrite,
            .size   = 256,
        },
    });
    (void)graph.addPass(
        "uniform-reader",
        [=](RGPassBuilder& pass) { pass.uniformRead(imported); },
        [](RGRenderContext&) {});

    ASSERT_TRUE(executor.execute(graph, cmdBuf.buffer));
    ASSERT_EQ(cmdBuf.sink.bufferBarriers.size(), 1u);
    EXPECT_EQ(cmdBuf.sink.bufferBarriers[0].srcStage, EPipelineStage::Host);
    EXPECT_EQ(cmdBuf.sink.bufferBarriers[0].dstStage, EPipelineStage::AllCommands);
    EXPECT_EQ(cmdBuf.sink.bufferBarriers[0].srcAccess, EResourceAccess::HostWrite);
    EXPECT_EQ(cmdBuf.sink.bufferBarriers[0].dstAccess, EResourceAccess::ShaderRead);
    EXPECT_EQ(cmdBuf.sink.bufferBarriers[0].size, 256u);
}

TEST(RenderGraphCoreTest, ExecutorTracksInitialStatesForNonOverlappingSharedBufferRanges)
{
    TestResourceFactory factory;
    TestCommandBuffer   cmdBuf;
    RenderGraphExecutor executor(factory);
    RenderGraph         graph;
    TestBuffer           uploadBuffer(BufferCreateInfo{
        .label = "shared.upload",
        .usage = EBufferUsage::UniformBuffer,
        .size  = 512,
    });

    const auto frameSlice = graph.importBuffer(RGImportedBufferDesc{
        .desc = RGBufferDesc{
            .label = "shared.upload.frame",
            .usage = EBufferUsage::UniformBuffer,
            .size  = 512,
        },
        .buffer = &uploadBuffer,
        .initialState = BufferResourceState{
            .stages = EPipelineStage::Host,
            .access = EResourceAccess::HostWrite,
            .offset = 0,
            .size   = 128,
        },
    });
    const auto lightSlice = graph.importBuffer(RGImportedBufferDesc{
        .desc = RGBufferDesc{
            .label = "shared.upload.light",
            .usage = EBufferUsage::UniformBuffer,
            .size  = 512,
        },
        .buffer = &uploadBuffer,
        .initialState = BufferResourceState{
            .stages = EPipelineStage::Host,
            .access = EResourceAccess::HostWrite,
            .offset = 256,
            .size   = 128,
        },
    });

    (void)graph.addPass(
        "shared-upload-reader",
        [=](RGPassBuilder& pass) {
            pass.uniformRead(frameSlice, RGBufferRange{.offset = 0, .size = 128});
            pass.uniformRead(lightSlice, RGBufferRange{.offset = 256, .size = 128});
        },
        [](RGRenderContext&) {});

    ASSERT_TRUE(executor.execute(graph, cmdBuf.buffer));
    ASSERT_EQ(cmdBuf.sink.bufferBarriers.size(), 2u);
    EXPECT_EQ(cmdBuf.sink.bufferBarriers[0].srcAccess, EResourceAccess::HostWrite);
    EXPECT_EQ(cmdBuf.sink.bufferBarriers[0].offset, 0u);
    EXPECT_EQ(cmdBuf.sink.bufferBarriers[0].size, 128u);
    EXPECT_EQ(cmdBuf.sink.bufferBarriers[1].srcAccess, EResourceAccess::HostWrite);
    EXPECT_EQ(cmdBuf.sink.bufferBarriers[1].offset, 256u);
    EXPECT_EQ(cmdBuf.sink.bufferBarriers[1].size, 128u);
}

TEST(RenderGraphCoreTest, ExecutorRetainsImportedBufferKeepAliveResources)
{
    TestResourceFactory factory;
    TestCommandBuffer   cmdBuf;
    RenderGraphExecutor executor(factory);
    RenderGraph         graph;
    TestBuffer          storageBuffer(BufferCreateInfo{
        .label = "point.visible",
        .usage = EBufferUsage::StorageBuffer,
        .size  = 512,
    });
    auto owner = std::make_shared<int>(42);

    const auto imported = graph.importBuffer(RGImportedBufferDesc{
        .desc = RGBufferDesc{
            .label = "point.visible",
            .usage = EBufferUsage::StorageBuffer,
            .size  = 512,
        },
        .buffer = &storageBuffer,
        .initialState = BufferResourceState{
            .stages = EPipelineStage::Host,
            .access = EResourceAccess::HostWrite,
            .size   = 512,
        },
        .retainedResources = {owner},
    });
    (void)graph.addPass(
        "storage-reader",
        [=](RGPassBuilder& pass) { pass.storageRead(imported); },
        [](RGRenderContext&) {});

    ASSERT_TRUE(executor.execute(graph, cmdBuf.buffer));
    ASSERT_EQ(cmdBuf.buffer.retiredResources.size(), 1u);
    EXPECT_EQ(cmdBuf.buffer.retiredResources[0].get(), owner.get());
}

TEST(RenderGraphCoreTest, ExecutorRestoresImportedBufferFinalStateAfterTransferPass)
{
    TestResourceFactory factory;
    TestCommandBuffer   cmdBuf;
    RenderGraphExecutor executor(factory);
    RenderGraph         graph;
    TestBuffer          readbackBuffer(BufferCreateInfo{
        .label = "readback.dst",
        .usage = EBufferUsage::TransferDst,
        .size  = 512,
    });

    const auto imported = graph.importBuffer(RGImportedBufferDesc{
        .desc = RGBufferDesc{
            .label = "readback.dst",
            .usage = EBufferUsage::TransferDst,
            .size  = 512,
        },
        .buffer = &readbackBuffer,
        .finalState = BufferResourceState{
            .stages = EPipelineStage::Host,
            .access = EResourceAccess::HostRead,
            .size   = 512,
        },
    });
    (void)graph.addPass(
        "copy-readback",
        [=](RGPassBuilder& pass) { pass.transferDst(imported); },
        [](RGRenderContext&) {});

    ASSERT_TRUE(executor.execute(graph, cmdBuf.buffer));
    ASSERT_EQ(cmdBuf.sink.bufferBarriers.size(), 2u);
    EXPECT_EQ(cmdBuf.sink.bufferBarriers[0].dstStage, EPipelineStage::Transfer);
    EXPECT_EQ(cmdBuf.sink.bufferBarriers[0].dstAccess, EResourceAccess::TransferWrite);
    EXPECT_EQ(cmdBuf.sink.bufferBarriers[1].srcStage, EPipelineStage::Transfer);
    EXPECT_EQ(cmdBuf.sink.bufferBarriers[1].dstStage, EPipelineStage::Host);
    EXPECT_EQ(cmdBuf.sink.bufferBarriers[1].srcAccess, EResourceAccess::TransferWrite);
    EXPECT_EQ(cmdBuf.sink.bufferBarriers[1].dstAccess, EResourceAccess::HostRead);
    EXPECT_EQ(cmdBuf.sink.bufferBarriers[1].size, 512u);
}

TEST(RenderGraphCoreTest, ExecuteCompiledRestoresImportedBufferFinalStateAfterTransferPass)
{
    TestResourceFactory factory;
    TestCommandBuffer   cmdBuf;
    RenderGraphExecutor executor(factory);
    RenderGraph         graph;
    TestBuffer          readbackBuffer(BufferCreateInfo{
        .label = "readback.dst",
        .usage = EBufferUsage::TransferDst,
        .size  = 512,
    });

    const auto imported = graph.importBuffer(RGImportedBufferDesc{
        .desc = RGBufferDesc{
            .label = "readback.dst",
            .usage = EBufferUsage::TransferDst,
            .size  = 512,
        },
        .buffer = &readbackBuffer,
        .finalState = BufferResourceState{
            .stages = EPipelineStage::Host,
            .access = EResourceAccess::HostRead,
            .size   = 512,
        },
    });
    (void)graph.addPass(
        "copy-readback",
        [=](RGPassBuilder& pass) { pass.transferDst(imported); },
        [](RGRenderContext&) {});

    RGCompiledGraph compiled;
    ASSERT_TRUE(executor.prepare(graph, compiled));
    ASSERT_TRUE(compiled.isValid());
    ASSERT_TRUE(executor.executeCompiled(graph, compiled, cmdBuf.buffer));
    ASSERT_EQ(cmdBuf.sink.bufferBarriers.size(), 2u);
    EXPECT_EQ(cmdBuf.sink.bufferBarriers[0].dstStage, EPipelineStage::Transfer);
    EXPECT_EQ(cmdBuf.sink.bufferBarriers[0].dstAccess, EResourceAccess::TransferWrite);
    EXPECT_EQ(cmdBuf.sink.bufferBarriers[1].srcStage, EPipelineStage::Transfer);
    EXPECT_EQ(cmdBuf.sink.bufferBarriers[1].dstStage, EPipelineStage::Host);
    EXPECT_EQ(cmdBuf.sink.bufferBarriers[1].srcAccess, EResourceAccess::TransferWrite);
    EXPECT_EQ(cmdBuf.sink.bufferBarriers[1].dstAccess, EResourceAccess::HostRead);
    EXPECT_EQ(cmdBuf.sink.bufferBarriers[1].size, 512u);
}

TEST(RenderGraphCoreTest, ResolveTextureRetainsImportedTextureKeepAliveResources)
{
    TestResourceFactory factory;
    TestCommandBuffer   cmdBuf;
    RenderGraphExecutor executor(factory);
    RenderGraph         graph;

    auto existingImage = std::make_shared<TestImage>(ImageCreateInfo{
        .label       = "post.input",
        .format      = EFormat::R16G16B16A16_SFLOAT,
        .extent      = {.width = 128, .height = 128, .depth = 1},
        .mipLevels   = 1,
        .arrayLayers = 1,
        .usage       = EImageUsage::Sampled | EImageUsage::TransferSrc,
    });
    auto existingView = factory.createImageView(existingImage, ImageViewCreateInfo{
        .label       = "post.input.view",
        .viewType    = EImageViewType::View2D,
        .aspectFlags = EImageAspect::Color,
    });
    auto owner = std::make_shared<int>(77);

    const auto imported = graph.importTexture(RGImportedTextureDesc{
        .desc = RGTextureDesc{
            .label  = "post.input",
            .format = EFormat::R16G16B16A16_SFLOAT,
            .extent = Extent3D{128, 128, 1},
            .usage  = EImageUsage::Sampled | EImageUsage::TransferSrc,
        },
        .importDesc = ImportedImageDesc{
            .label        = "post.input",
            .nativeHandle = static_cast<void*>(existingImage->getHandle()),
            .format       = EFormat::R16G16B16A16_SFLOAT,
            .usage        = EImageUsage::Sampled | EImageUsage::TransferSrc,
            .extent       = Extent3D{128, 128, 1},
        },
        .resource = makeTestImageResource(existingImage, existingView),
        .retainedResources = {owner},
    });
    (void)graph.addPass(
        "sample-reader",
        [=](RGPassBuilder& pass) { pass.read(imported); },
        [=](RGRenderContext& ctx) {
            const auto* resolved = ctx.resolveTexture(imported);
            ASSERT_NE(resolved, nullptr);
            ASSERT_EQ(resolved->getImage(), existingImage.get());
            ASSERT_EQ(resolved->getImageView(), existingView.get());
        });

    ASSERT_TRUE(executor.execute(graph, cmdBuf.buffer));
    ASSERT_EQ(cmdBuf.buffer.retiredResources.size(), 3u);
    EXPECT_EQ(cmdBuf.buffer.retiredResources[0].get(), existingImage.get());
    EXPECT_EQ(cmdBuf.buffer.retiredResources[1].get(), existingView.get());
    EXPECT_EQ(cmdBuf.buffer.retiredResources[2].get(), owner.get());
}

TEST(RenderGraphCoreTest, PassBindingContextResolvesTextureDescriptorAndRetainsOwners)
{
    TestResourceFactory factory;
    TestCommandBuffer   cmdBuf;
    RenderGraphExecutor executor(factory);
    RenderGraph         graph;
    TestSampler         sampler;

    auto existingImage = std::make_shared<TestImage>(ImageCreateInfo{
        .label       = "binding.input",
        .format      = EFormat::R16G16B16A16_SFLOAT,
        .extent      = {.width = 128, .height = 128, .depth = 1},
        .mipLevels   = 1,
        .arrayLayers = 1,
        .usage       = EImageUsage::Sampled,
    });
    auto existingView = factory.createImageView(existingImage, ImageViewCreateInfo{
        .label       = "binding.input.view",
        .viewType    = EImageViewType::View2D,
        .aspectFlags = EImageAspect::Color,
    });
    auto owner = std::make_shared<int>(99);

    const auto imported = graph.importTexture(RGImportedTextureDesc{
        .desc = RGTextureDesc{
            .label  = "binding.input",
            .format = EFormat::R16G16B16A16_SFLOAT,
            .extent = Extent3D{128, 128, 1},
            .usage  = EImageUsage::Sampled,
        },
        .importDesc = ImportedImageDesc{
            .label        = "binding.input",
            .nativeHandle = static_cast<void*>(existingImage->getHandle()),
            .format       = EFormat::R16G16B16A16_SFLOAT,
            .usage        = EImageUsage::Sampled,
            .extent       = Extent3D{128, 128, 1},
        },
        .resource = makeTestImageResource(existingImage, existingView),
        .retainedResources = {owner},
    });

    std::optional<DescriptorImageInfo> resolved;
    (void)graph.addPass(
        "binding-reader",
        [=](RGPassBuilder& pass) { pass.read(imported); },
        [&](RGRenderContext& ctx) {
            resolved = ctx.getBindingContext().resolveTextureDescriptor(imported, &sampler);
        });

    ASSERT_TRUE(executor.execute(graph, cmdBuf.buffer));
    ASSERT_TRUE(resolved.has_value());
    EXPECT_EQ(resolved->imageView, existingView->getHandle());
    EXPECT_EQ(resolved->sampler, sampler.getHandle());
    EXPECT_EQ(resolved->imageLayout, EImageLayout::ShaderReadOnlyOptimal);

    ASSERT_EQ(cmdBuf.buffer.retiredResources.size(), 3u);
    EXPECT_EQ(cmdBuf.buffer.retiredResources[0].get(), existingImage.get());
    EXPECT_EQ(cmdBuf.buffer.retiredResources[1].get(), existingView.get());
    EXPECT_EQ(cmdBuf.buffer.retiredResources[2].get(), owner.get());
}

TEST(RenderGraphCoreTest, PassBindingContextResolvesBufferDescriptorWithDeclaredRange)
{
    TestResourceFactory factory;
    TestCommandBuffer   cmdBuf;
    RenderGraphExecutor executor(factory);
    RenderGraph         graph;
    TestBuffer          backing(BufferCreateInfo{
        .label = "binding.ubo",
        .usage = EBufferUsage::UniformBuffer,
        .size  = 256,
    });
    auto owner = std::make_shared<int>(123);

    const auto imported = graph.importBuffer(RGImportedBufferDesc{
        .desc = RGBufferDesc{
            .label = "binding.ubo",
            .usage = EBufferUsage::UniformBuffer,
            .size  = 256,
        },
        .buffer            = &backing,
        .retainedResources = {owner},
    });

    std::optional<DescriptorBufferInfo> resolved;
    (void)graph.addPass(
        "binding-ubo",
        [=](RGPassBuilder& pass) { pass.uniformRead(imported, RGBufferRange{.offset = 64, .size = 128}); },
        [&](RGRenderContext& ctx) {
            resolved = ctx.getBindingContext().resolveBufferDescriptor(imported);
        });

    ASSERT_TRUE(executor.execute(graph, cmdBuf.buffer));
    ASSERT_TRUE(resolved.has_value());
    EXPECT_EQ(resolved->buffer, backing.getHandle());
    EXPECT_EQ(resolved->offset, 64u);
    EXPECT_EQ(resolved->range, 128u);
    ASSERT_EQ(cmdBuf.buffer.retiredResources.size(), 1u);
    EXPECT_EQ(cmdBuf.buffer.retiredResources[0].get(), owner.get());
}

TEST(RenderGraphCoreTest, ResourceRegistryRefreshesImportedBufferKeepAliveWithoutReplacingBuffer)
{
    auto& deletionQueue = DeferredDeletionQueue::get();
    deletionQueue.flushAll();
    deletionQueue.init(/*framesInFlight=*/1);

    TestResourceFactory factory;
    RenderGraphResourceRegistry registry(factory);
    TestBuffer importedBacking(BufferCreateInfo{
        .label = "external.visible",
        .usage = EBufferUsage::StorageBuffer,
        .size  = 512,
    });

    RGBufferHandle handle{};
    std::weak_ptr<int> ownerAWeak;
    {
        RenderGraph graphA;
        auto ownerA = std::make_shared<int>(1);
        ownerAWeak = ownerA;
        handle = graphA.importBuffer(RGImportedBufferDesc{
            .desc = RGBufferDesc{
                .label = "external.visible",
                .usage = EBufferUsage::StorageBuffer,
                .size  = 512,
            },
            .buffer = &importedBacking,
            .retainedResources = {ownerA},
        });
        registry.sync(graphA);
        ownerA.reset();
    }

    EXPECT_FALSE(ownerAWeak.expired());
    EXPECT_EQ(registry.resolveBuffer(handle), &importedBacking);
    EXPECT_EQ(factory.createdBuffers, 0u);

    std::weak_ptr<int> ownerBWeak;
    {
        RenderGraph graphB;
        auto ownerB = std::make_shared<int>(2);
        ownerBWeak = ownerB;
        (void)graphB.importBuffer(RGImportedBufferDesc{
            .desc = RGBufferDesc{
                .label = "external.visible",
                .usage = EBufferUsage::StorageBuffer,
                .size  = 512,
            },
            .buffer = &importedBacking,
            .retainedResources = {ownerB},
        });
        registry.sync(graphB);
        ownerB.reset();
    }

    EXPECT_FALSE(ownerAWeak.expired());
    EXPECT_FALSE(ownerBWeak.expired());
    EXPECT_EQ(registry.resolveBuffer(handle), &importedBacking);
    EXPECT_EQ(factory.createdBuffers, 0u);

    registry.clear();
    EXPECT_FALSE(ownerAWeak.expired());
    EXPECT_FALSE(ownerBWeak.expired());
    deletionQueue.flushAll();
    EXPECT_TRUE(ownerAWeak.expired());
    EXPECT_TRUE(ownerBWeak.expired());
}

TEST(RenderGraphCoreTest, ResourceRegistryDoesNotRetireImportedBufferKeepAliveWhenOwnerIsUnchanged)
{
    auto& deletionQueue = DeferredDeletionQueue::get();
    deletionQueue.flushAll();
    deletionQueue.init(/*framesInFlight=*/1);

    TestResourceFactory factory;
    RenderGraphResourceRegistry registry(factory);
    TestBuffer importedBacking(BufferCreateInfo{
        .label = "external.stable.visible",
        .usage = EBufferUsage::StorageBuffer,
        .size  = 512,
    });

    auto owner = std::make_shared<int>(5);
    std::weak_ptr<int> ownerWeak = owner;

    {
        RenderGraph graphA;
        (void)graphA.importBuffer(RGImportedBufferDesc{
            .desc = RGBufferDesc{
                .label = "external.stable.visible",
                .usage = EBufferUsage::StorageBuffer,
                .size  = 512,
            },
            .buffer = &importedBacking,
            .retainedResources = {owner},
        });
        registry.sync(graphA);
        EXPECT_EQ(deletionQueue.pendingCount(), 0u);

        RenderGraph graphB;
        (void)graphB.importBuffer(RGImportedBufferDesc{
            .desc = RGBufferDesc{
                .label = "external.stable.visible",
                .usage = EBufferUsage::StorageBuffer,
                .size  = 512,
            },
            .buffer = &importedBacking,
            .retainedResources = {owner},
        });
        registry.sync(graphB);
        EXPECT_EQ(deletionQueue.pendingCount(), 0u);
    }

    owner.reset();
    EXPECT_FALSE(ownerWeak.expired());

    registry.clear();
    EXPECT_EQ(deletionQueue.pendingCount(), 1u);
    deletionQueue.flushAll();
    EXPECT_TRUE(ownerWeak.expired());
}

TEST(RenderGraphCoreTest, ResourceRegistryPrunesImportedBufferKeepAliveWhenBufferIsRemoved)
{
    auto& deletionQueue = DeferredDeletionQueue::get();
    deletionQueue.flushAll();

    TestResourceFactory factory;
    RenderGraphResourceRegistry registry(factory);
    TestBuffer importedBacking(BufferCreateInfo{
        .label = "external.cull.instances",
        .usage = EBufferUsage::StorageBuffer,
        .size  = 256,
    });

    std::weak_ptr<int> ownerWeak;
    {
        RenderGraph graph;
        auto owner = std::make_shared<int>(7);
        ownerWeak = owner;
        (void)graph.importBuffer(RGImportedBufferDesc{
            .desc = RGBufferDesc{
                .label = "external.cull.instances",
                .usage = EBufferUsage::StorageBuffer,
                .size  = 256,
            },
            .buffer = &importedBacking,
            .retainedResources = {owner},
        });
        registry.sync(graph);
        owner.reset();
    }

    EXPECT_FALSE(ownerWeak.expired());

    RenderGraph emptyGraph;
    registry.sync(emptyGraph);
    if (deletionQueue.isInitialized()) {
        EXPECT_FALSE(ownerWeak.expired());
        deletionQueue.flushAll();
    }
    EXPECT_TRUE(ownerWeak.expired());
}

TEST(RenderGraphCoreTest, ResourceRegistryPruneDefersImportedBufferKeepAliveReleaseThroughDeletionQueue)
{
    auto& deletionQueue = DeferredDeletionQueue::get();
    deletionQueue.flushAll();
    deletionQueue.init(/*framesInFlight=*/1);

    TestResourceFactory factory;
    RenderGraphResourceRegistry registry(factory);
    TestBuffer importedBacking(BufferCreateInfo{
        .label = "external.async.instances",
        .usage = EBufferUsage::StorageBuffer,
        .size  = 256,
    });

    std::weak_ptr<int> ownerWeak;
    {
        RenderGraph graph;
        auto owner = std::make_shared<int>(11);
        ownerWeak = owner;
        (void)graph.importBuffer(RGImportedBufferDesc{
            .desc = RGBufferDesc{
                .label = "external.async.instances",
                .usage = EBufferUsage::StorageBuffer,
                .size  = 256,
            },
            .buffer = &importedBacking,
            .retainedResources = {owner},
        });
        registry.sync(graph);
        owner.reset();
    }

    EXPECT_FALSE(ownerWeak.expired());

    RenderGraph emptyGraph;
    registry.sync(emptyGraph);
    EXPECT_FALSE(ownerWeak.expired());

    deletionQueue.flushAll();
    EXPECT_TRUE(ownerWeak.expired());
}

TEST(RenderGraphCoreTest, ResourceRegistryDoesNotRetireImportedTextureKeepAliveWhenOwnerIsUnchanged)
{
    auto& deletionQueue = DeferredDeletionQueue::get();
    deletionQueue.flushAll();
    deletionQueue.init(/*framesInFlight=*/1);

    TestResourceFactory factory;
    RenderGraphResourceRegistry registry(factory);
    auto existingImage = std::make_shared<TestImage>(ImageCreateInfo{
        .label       = "existing.stable.color",
        .format      = EFormat::R8G8B8A8_UNORM,
        .extent      = {.width = 128, .height = 128, .depth = 1},
        .mipLevels   = 1,
        .arrayLayers = 1,
        .usage       = EImageUsage::ColorAttachment | EImageUsage::Sampled,
    });
    auto existingView = factory.createImageView(existingImage, ImageViewCreateInfo{
        .label       = "existing.stable.color.view",
        .viewType    = EImageViewType::View2D,
        .aspectFlags = EImageAspect::Color,
    });

    auto owner = std::make_shared<int>(9);
    std::weak_ptr<int> ownerWeak = owner;
    auto sharedResource = makeTestImageResource(existingImage, existingView);

    {
        RenderGraph graphA;
        (void)graphA.importTexture(RGImportedTextureDesc{
            .desc = RGTextureDesc{
                .label  = "existing.stable.color.import",
                .format = EFormat::R8G8B8A8_UNORM,
                .extent = Extent3D{128, 128, 1},
                .usage  = EImageUsage::ColorAttachment | EImageUsage::Sampled,
            },
            .importDesc = ImportedImageDesc{
                .label        = "existing.stable.color.import",
                .nativeHandle = static_cast<void*>(existingImage->getHandle()),
                .format       = EFormat::R8G8B8A8_UNORM,
                .usage        = EImageUsage::ColorAttachment | EImageUsage::Sampled,
                .extent       = Extent3D{128, 128, 1},
            },
            .resource = sharedResource,
            .retainedResources = {owner},
        });
        registry.sync(graphA);
        EXPECT_EQ(deletionQueue.pendingCount(), 0u);

        RenderGraph graphB;
        (void)graphB.importTexture(RGImportedTextureDesc{
            .desc = RGTextureDesc{
                .label  = "existing.stable.color.import",
                .format = EFormat::R8G8B8A8_UNORM,
                .extent = Extent3D{128, 128, 1},
                .usage  = EImageUsage::ColorAttachment | EImageUsage::Sampled,
            },
            .importDesc = ImportedImageDesc{
                .label        = "existing.stable.color.import",
                .nativeHandle = static_cast<void*>(existingImage->getHandle()),
                .format       = EFormat::R8G8B8A8_UNORM,
                .usage        = EImageUsage::ColorAttachment | EImageUsage::Sampled,
                .extent       = Extent3D{128, 128, 1},
            },
            .resource = sharedResource,
            .retainedResources = {owner},
        });
        registry.sync(graphB);
        EXPECT_EQ(deletionQueue.pendingCount(), 0u);
    }

    owner.reset();
    EXPECT_FALSE(ownerWeak.expired());

    registry.clear();
    EXPECT_EQ(deletionQueue.pendingCount(), 1u);
    deletionQueue.flushAll();
    EXPECT_TRUE(ownerWeak.expired());
}

TEST(RenderGraphCoreTest, ResourceRegistryClearDefersImportedBufferKeepAliveReleaseThroughDeletionQueue)
{
    auto& deletionQueue = DeferredDeletionQueue::get();
    deletionQueue.flushAll();
    deletionQueue.init(/*framesInFlight=*/1);

    TestResourceFactory factory;
    RenderGraphResourceRegistry registry(factory);
    TestBuffer importedBacking(BufferCreateInfo{
        .label = "external.deferred.visible",
        .usage = EBufferUsage::StorageBuffer,
        .size  = 512,
    });

    std::weak_ptr<int> ownerWeak;
    {
        RenderGraph graph;
        auto owner = std::make_shared<int>(29);
        ownerWeak = owner;
        (void)graph.importBuffer(RGImportedBufferDesc{
            .desc = RGBufferDesc{
                .label = "external.deferred.visible",
                .usage = EBufferUsage::StorageBuffer,
                .size  = 512,
            },
            .buffer = &importedBacking,
            .retainedResources = {owner},
        });
        registry.sync(graph);
        owner.reset();
    }

    EXPECT_FALSE(ownerWeak.expired());

    registry.clear();
    EXPECT_FALSE(ownerWeak.expired());

    deletionQueue.flushAll();
    EXPECT_TRUE(ownerWeak.expired());
}

TEST(RenderGraphCoreTest, ExecutorSmokeRunsClearAndCopyCallbacks)
{
    TestResourceFactory      factory;
    TestCommandBuffer        cmdBuf;
    RenderGraphExecutor      executor(factory);
    RenderGraph              graph;
    std::vector<std::string> executionOrder;

    const auto colorTarget = graph.createTexture(RGTextureDesc{
        .label  = "postprocess.output",
        .format = EFormat::R8G8B8A8_UNORM,
        .extent = Extent3D{256, 256, 1},
        .usage  = EImageUsage::ColorAttachment | EImageUsage::Sampled,
    });

    TestBuffer importedSrc(BufferCreateInfo{
        .label = "upload.src",
        .usage = EBufferUsage::TransferSrc,
        .size  = 256,
    });
    const auto srcBuffer = graph.importBuffer(RGImportedBufferDesc{
        .desc = RGBufferDesc{
            .label = "upload.src",
            .usage = EBufferUsage::TransferSrc,
            .size  = 256,
        },
        .buffer = &importedSrc,
    });
    const auto dstBuffer = graph.createBuffer(RGBufferDesc{
        .label = "gpu.dst",
        .usage = EBufferUsage::TransferDst,
        .size  = 256,
    });

    (void)graph.addPass(
        "clear",
        [&](RGPassBuilder& pass) {
            pass.useColorAttachment(colorTarget);
        },
        [&](RGRenderContext& ctx) {
            executionOrder.push_back(ctx.getPass().name);
            ctx.beginColorRendering({
                .color = colorTarget,
                .renderArea = Rect2D{
                    .offset = glm::vec2{0.0f, 0.0f},
                    .extent = glm::vec2{256.0f, 256.0f},
                },
                .clearValue = ClearValue(0.0f, 0.0f, 0.0f, 1.0f),
            });
            ctx.endRendering();
        });

    (void)graph.addPass(
        "copy",
        [&](RGPassBuilder& pass) {
            pass.transferSrc(srcBuffer);
            pass.transferDst(dstBuffer);
        },
        [&](RGRenderContext& ctx) {
            executionOrder.push_back(ctx.getPass().name);
            ctx.copyBuffer(srcBuffer, dstBuffer, 256);
        });

    RGCompiledGraph compiled;
    ASSERT_TRUE(executor.execute(graph, cmdBuf.buffer, &compiled));
    ASSERT_TRUE(compiled.isValid());
    EXPECT_EQ(executionOrder, (std::vector<std::string>{"clear", "copy"}));
    EXPECT_EQ(cmdBuf.sink.beginRenderingCount, 1u);
    EXPECT_EQ(cmdBuf.sink.endRenderingCount, 1u);
    ASSERT_EQ(cmdBuf.sink.copyBuffers.size(), 1u);
    EXPECT_EQ(cmdBuf.sink.copyBuffers[0].size, 256u);
    ASSERT_EQ(cmdBuf.sink.transitions.size(), 1u);
    EXPECT_EQ(cmdBuf.sink.transitions[0].newLayout, EImageLayout::ColorAttachmentOptimal);
    ASSERT_EQ(cmdBuf.sink.bufferBarriers.size(), 2u);
    EXPECT_EQ(cmdBuf.sink.bufferBarriers[0].dstAccess, EResourceAccess::TransferRead);
    EXPECT_EQ(cmdBuf.sink.bufferBarriers[1].dstAccess, EResourceAccess::TransferWrite);
}

TEST(RenderGraphCoreTest, BufferCopyHelperDeclaresDependencyRangeAndExecutesCopy)
{
    TestResourceFactory factory;
    TestCommandBuffer   cmdBuf;
    RenderGraphExecutor executor(factory);
    RenderGraph         graph;

    TestBuffer srcBacking(BufferCreateInfo{
        .label = "copy.src",
        .usage = EBufferUsage::TransferSrc,
        .size  = 128,
    });
    TestBuffer dstBacking(BufferCreateInfo{
        .label = "copy.dst",
        .usage = EBufferUsage::TransferDst,
        .size  = 256,
    });

    const auto src = graph.importBuffer(RGImportedBufferDesc{
        .desc = RGBufferDesc{
            .label = "copy.src",
            .usage = EBufferUsage::TransferSrc,
            .size  = 128,
        },
        .buffer = &srcBacking,
    });
    const auto dst = graph.importBuffer(RGImportedBufferDesc{
        .desc = RGBufferDesc{
            .label = "copy.dst",
            .usage = EBufferUsage::TransferDst,
            .size  = 256,
        },
        .buffer = &dstBacking,
    });

    const auto dependency = graph.addPass(
        "copy.prepare",
        [](RGPassBuilder& pass) {
            pass.declareCompute();
        });
    const auto copy = addBufferCopyPass(graph, RGBufferCopyParams{
        .label = "copy.helper",
        .copies = {
            RGBufferCopyRegion{
                .source            = src,
                .destination       = dst,
                .size              = 32,
                .sourceOffset      = 16,
                .destinationOffset = 64,
            },
            RGBufferCopyRegion{
                .source            = src,
                .destination       = dst,
                .size              = 16,
                .sourceOffset      = 80,
                .destinationOffset = 128,
            },
        },
        .dependency = dependency,
    });

    const auto* copyPass = graph.getPass(copy);
    ASSERT_NE(copyPass, nullptr);
    EXPECT_EQ(copyPass->name, "copy.helper");
    EXPECT_EQ(copyPass->kind, ERGPassKind::Copy);
    ASSERT_EQ(copyPass->dependencies.size(), 1u);
    EXPECT_EQ(copyPass->dependencies[0], dependency);
    ASSERT_EQ(copyPass->buffers.size(), 4u);
    EXPECT_EQ(copyPass->buffers[0].handle, src);
    EXPECT_EQ(copyPass->buffers[0].access, ERGBufferAccess::TransferRead);
    EXPECT_EQ(copyPass->buffers[0].range.offset, 16u);
    EXPECT_EQ(copyPass->buffers[0].range.size, 32u);
    EXPECT_EQ(copyPass->buffers[1].handle, dst);
    EXPECT_EQ(copyPass->buffers[1].access, ERGBufferAccess::TransferWrite);
    EXPECT_EQ(copyPass->buffers[1].range.offset, 64u);
    EXPECT_EQ(copyPass->buffers[1].range.size, 32u);
    EXPECT_EQ(copyPass->buffers[2].handle, src);
    EXPECT_EQ(copyPass->buffers[2].access, ERGBufferAccess::TransferRead);
    EXPECT_EQ(copyPass->buffers[2].range.offset, 80u);
    EXPECT_EQ(copyPass->buffers[2].range.size, 16u);
    EXPECT_EQ(copyPass->buffers[3].handle, dst);
    EXPECT_EQ(copyPass->buffers[3].access, ERGBufferAccess::TransferWrite);
    EXPECT_EQ(copyPass->buffers[3].range.offset, 128u);
    EXPECT_EQ(copyPass->buffers[3].range.size, 16u);

    ASSERT_TRUE(executor.execute(graph, cmdBuf.buffer));
    ASSERT_EQ(cmdBuf.sink.copyBuffers.size(), 2u);
    EXPECT_EQ(cmdBuf.sink.copyBuffers[0].size, 32u);
    EXPECT_EQ(cmdBuf.sink.copyBuffers[0].srcOffset, 16u);
    EXPECT_EQ(cmdBuf.sink.copyBuffers[0].dstOffset, 64u);
    EXPECT_EQ(cmdBuf.sink.copyBuffers[1].size, 16u);
    EXPECT_EQ(cmdBuf.sink.copyBuffers[1].srcOffset, 80u);
    EXPECT_EQ(cmdBuf.sink.copyBuffers[1].dstOffset, 128u);
}

TEST(RenderGraphCoreTest, ExecutorRestoresImportedTextureFinalLayoutAfterTransferPass)
{
    TestResourceFactory factory;
    TestCommandBuffer   cmdBuf;
    RenderGraphExecutor executor(factory);
    RenderGraph         graph;

    auto sharedImage = std::make_shared<TestImage>(ImageCreateInfo{
        .label         = "swapchain",
        .format        = EFormat::B8G8R8A8_UNORM,
        .extent        = {.width = 1280, .height = 720, .depth = 1},
        .usage         = EImageUsage::ColorAttachment | EImageUsage::TransferDst,
        .initialLayout = EImageLayout::Undefined,
    });
    auto sharedView = std::make_shared<TestImageView>(sharedImage, ImageViewCreateInfo{
        .label       = "swapchain.view",
        .aspectFlags = EImageAspect::Color,
        .levelCount  = 1,
        .layerCount  = 1,
    });

    const auto imported = graph.importTexture(RGImportedTextureDesc{
        .desc = RGTextureDesc{
            .label  = "swapchain",
            .format = EFormat::B8G8R8A8_UNORM,
            .extent = Extent3D{1280, 720, 1},
            .usage  = EImageUsage::ColorAttachment | EImageUsage::TransferDst,
        },
        .importDesc = ImportedImageDesc{
            .label         = "swapchain",
            .nativeHandle  = static_cast<void*>(sharedImage->getHandle()),
            .format        = EFormat::B8G8R8A8_UNORM,
            .usage         = EImageUsage::ColorAttachment | EImageUsage::TransferDst,
            .extent        = Extent3D{1280, 720, 1},
            .initialLayout = EImageLayout::Undefined,
            .finalLayout   = EImageLayout::PresentSrcKHR,
        },
        .resource = makeTestImageResource(sharedImage, sharedView),
    });

    (void)graph.addPass(
        "copy-to-swapchain",
        [&](RGPassBuilder& pass) {
            pass.transferDst(imported);
        },
        [](RGRenderContext&) {});

    ASSERT_TRUE(executor.execute(graph, cmdBuf.buffer));
    ASSERT_EQ(cmdBuf.sink.transitions.size(), 2u);
    EXPECT_EQ(cmdBuf.sink.transitions[0].newLayout, EImageLayout::TransferDst);
    EXPECT_EQ(cmdBuf.sink.transitions[1].oldLayout, EImageLayout::TransferDst);
    EXPECT_EQ(cmdBuf.sink.transitions[1].newLayout, EImageLayout::PresentSrcKHR);
}

TEST(RenderGraphCoreTest, DebugDumpIncludesImportedFinalizePlans)
{
    RenderGraph graph;

    auto sharedImage = std::make_shared<TestImage>(ImageCreateInfo{
        .label         = "swapchain",
        .format        = EFormat::B8G8R8A8_UNORM,
        .extent        = {.width = 1280, .height = 720, .depth = 1},
        .usage         = EImageUsage::ColorAttachment | EImageUsage::TransferDst,
        .initialLayout = EImageLayout::Undefined,
    });
    auto sharedView = std::make_shared<TestImageView>(sharedImage, ImageViewCreateInfo{
        .label       = "swapchain.view",
        .aspectFlags = EImageAspect::Color,
        .levelCount  = 1,
        .layerCount  = 1,
    });
    TestBuffer readbackBuffer(BufferCreateInfo{
        .label = "readback.dst",
        .usage = EBufferUsage::TransferDst,
        .size  = 512,
    });

    (void)graph.importTexture(RGImportedTextureDesc{
        .desc = RGTextureDesc{
            .label  = "swapchain",
            .format = EFormat::B8G8R8A8_UNORM,
            .extent = Extent3D{1280, 720, 1},
            .usage  = EImageUsage::ColorAttachment | EImageUsage::TransferDst,
        },
        .importDesc = ImportedImageDesc{
            .label         = "swapchain",
            .nativeHandle  = static_cast<void*>(sharedImage->getHandle()),
            .format        = EFormat::B8G8R8A8_UNORM,
            .usage         = EImageUsage::ColorAttachment | EImageUsage::TransferDst,
            .extent        = Extent3D{1280, 720, 1},
            .initialLayout = EImageLayout::Undefined,
            .finalLayout   = EImageLayout::PresentSrcKHR,
        },
        .resource = makeTestImageResource(sharedImage, sharedView),
    });
    (void)graph.importBuffer(RGImportedBufferDesc{
        .desc = RGBufferDesc{
            .label = "readback.dst",
            .usage = EBufferUsage::TransferDst,
            .size  = 512,
        },
        .buffer = &readbackBuffer,
        .finalState = BufferResourceState{
            .stages = EPipelineStage::Host,
            .access = EResourceAccess::HostRead,
            .size   = 512,
        },
    });

    const auto dump = graph.debugDump(graph.compile());
    EXPECT_NE(dump.find("importedTextureFinalizes(1)"), std::string::npos);
    EXPECT_NE(dump.find("swapchain layout="), std::string::npos);
    EXPECT_NE(dump.find("importedBufferFinalizes(1)"), std::string::npos);
    EXPECT_NE(dump.find("readback.dst access="), std::string::npos);
}

TEST(RenderGraphCoreTest, ExecuteCompiledRestoresImportedTextureFinalLayoutAfterTransferPass)
{
    TestResourceFactory factory;
    TestCommandBuffer   cmdBuf;
    RenderGraphExecutor executor(factory);
    RenderGraph         graph;

    auto sharedImage = std::make_shared<TestImage>(ImageCreateInfo{
        .label         = "swapchain",
        .format        = EFormat::B8G8R8A8_UNORM,
        .extent        = {.width = 1280, .height = 720, .depth = 1},
        .usage         = EImageUsage::ColorAttachment | EImageUsage::TransferDst,
        .initialLayout = EImageLayout::Undefined,
    });
    auto sharedView = std::make_shared<TestImageView>(sharedImage, ImageViewCreateInfo{
        .label       = "swapchain.view",
        .aspectFlags = EImageAspect::Color,
        .levelCount  = 1,
        .layerCount  = 1,
    });

    const auto imported = graph.importTexture(RGImportedTextureDesc{
        .desc = RGTextureDesc{
            .label  = "swapchain",
            .format = EFormat::B8G8R8A8_UNORM,
            .extent = Extent3D{1280, 720, 1},
            .usage  = EImageUsage::ColorAttachment | EImageUsage::TransferDst,
        },
        .importDesc = ImportedImageDesc{
            .label         = "swapchain",
            .nativeHandle  = static_cast<void*>(sharedImage->getHandle()),
            .format        = EFormat::B8G8R8A8_UNORM,
            .usage         = EImageUsage::ColorAttachment | EImageUsage::TransferDst,
            .extent        = Extent3D{1280, 720, 1},
            .initialLayout = EImageLayout::Undefined,
            .finalLayout   = EImageLayout::PresentSrcKHR,
        },
        .resource = makeTestImageResource(sharedImage, sharedView),
    });

    (void)graph.addPass(
        "copy-to-swapchain",
        [&](RGPassBuilder& pass) {
            pass.transferDst(imported);
        },
        [](RGRenderContext&) {});

    RGCompiledGraph compiled;
    ASSERT_TRUE(executor.prepare(graph, compiled));
    ASSERT_TRUE(compiled.isValid());
    ASSERT_TRUE(executor.executeCompiled(graph, compiled, cmdBuf.buffer));
    ASSERT_EQ(cmdBuf.sink.transitions.size(), 2u);
    EXPECT_EQ(cmdBuf.sink.transitions[0].newLayout, EImageLayout::TransferDst);
    EXPECT_EQ(cmdBuf.sink.transitions[1].oldLayout, EImageLayout::TransferDst);
    EXPECT_EQ(cmdBuf.sink.transitions[1].newLayout, EImageLayout::PresentSrcKHR);
}

TEST(RenderGraphCoreTest, ExecuteWrapperMatchesPrepareAndExecuteCompiledForImportedFinalizeContract)
{
    auto buildGraph = [](TestResourceFactory&, TestBuffer& readbackBuffer) {
        RenderGraph graph;

        auto sharedImage = std::make_shared<TestImage>(ImageCreateInfo{
            .label         = "swapchain",
            .format        = EFormat::B8G8R8A8_UNORM,
            .extent        = {.width = 1280, .height = 720, .depth = 1},
            .usage         = EImageUsage::ColorAttachment | EImageUsage::TransferDst,
            .initialLayout = EImageLayout::Undefined,
        });
        auto sharedView = std::make_shared<TestImageView>(sharedImage, ImageViewCreateInfo{
            .label       = "swapchain.view",
            .aspectFlags = EImageAspect::Color,
            .levelCount  = 1,
            .layerCount  = 1,
        });

        const auto importedTexture = graph.importTexture(RGImportedTextureDesc{
            .desc = RGTextureDesc{
                .label  = "swapchain",
                .format = EFormat::B8G8R8A8_UNORM,
                .extent = Extent3D{1280, 720, 1},
                .usage  = EImageUsage::ColorAttachment | EImageUsage::TransferDst,
            },
            .importDesc = ImportedImageDesc{
                .label         = "swapchain",
                .nativeHandle  = static_cast<void*>(sharedImage->getHandle()),
                .format        = EFormat::B8G8R8A8_UNORM,
                .usage         = EImageUsage::ColorAttachment | EImageUsage::TransferDst,
                .extent        = Extent3D{1280, 720, 1},
                .initialLayout = EImageLayout::Undefined,
                .finalLayout   = EImageLayout::PresentSrcKHR,
            },
            .resource = makeTestImageResource(sharedImage, sharedView),
        });
        const auto importedBuffer = graph.importBuffer(RGImportedBufferDesc{
            .desc = RGBufferDesc{
                .label = "readback.dst",
                .usage = EBufferUsage::TransferDst,
                .size  = 512,
            },
            .buffer = &readbackBuffer,
            .finalState = BufferResourceState{
                .stages = EPipelineStage::Host,
                .access = EResourceAccess::HostRead,
                .size   = 512,
            },
        });

        (void)graph.addPass(
            "copy-to-imported",
            [&](RGPassBuilder& pass) {
                pass.transferDst(importedTexture);
                pass.transferDst(importedBuffer);
            },
            [](RGRenderContext&) {});

        return graph;
    };

    TestResourceFactory factoryA;
    TestBuffer          readbackA(BufferCreateInfo{
        .label = "readback.dst",
        .usage = EBufferUsage::TransferDst,
        .size  = 512,
    });
    RenderGraphExecutor executeWrapperExecutor(factoryA);
    TestCommandBuffer   executeWrapperCmdBuf;
    auto                graphA = buildGraph(factoryA, readbackA);

    ASSERT_TRUE(executeWrapperExecutor.execute(graphA, executeWrapperCmdBuf.buffer));

    TestResourceFactory factoryB;
    TestBuffer          readbackB(BufferCreateInfo{
        .label = "readback.dst",
        .usage = EBufferUsage::TransferDst,
        .size  = 512,
    });
    RenderGraphExecutor compiledExecutor(factoryB);
    TestCommandBuffer   compiledCmdBuf;
    auto                graphB = buildGraph(factoryB, readbackB);
    RGCompiledGraph     compiled{};

    ASSERT_TRUE(compiledExecutor.prepare(graphB, compiled));
    ASSERT_TRUE(compiled.isValid());
    ASSERT_TRUE(compiledExecutor.executeCompiled(graphB, compiled, compiledCmdBuf.buffer));

    ASSERT_EQ(executeWrapperCmdBuf.sink.transitions.size(), compiledCmdBuf.sink.transitions.size());
    for (size_t i = 0; i < executeWrapperCmdBuf.sink.transitions.size(); ++i) {
        EXPECT_EQ(executeWrapperCmdBuf.sink.transitions[i].oldLayout, compiledCmdBuf.sink.transitions[i].oldLayout);
        EXPECT_EQ(executeWrapperCmdBuf.sink.transitions[i].newLayout, compiledCmdBuf.sink.transitions[i].newLayout);
    }

    ASSERT_EQ(executeWrapperCmdBuf.sink.bufferBarriers.size(), compiledCmdBuf.sink.bufferBarriers.size());
    for (size_t i = 0; i < executeWrapperCmdBuf.sink.bufferBarriers.size(); ++i) {
        EXPECT_EQ(executeWrapperCmdBuf.sink.bufferBarriers[i].srcStage, compiledCmdBuf.sink.bufferBarriers[i].srcStage);
        EXPECT_EQ(executeWrapperCmdBuf.sink.bufferBarriers[i].dstStage, compiledCmdBuf.sink.bufferBarriers[i].dstStage);
        EXPECT_EQ(executeWrapperCmdBuf.sink.bufferBarriers[i].srcAccess, compiledCmdBuf.sink.bufferBarriers[i].srcAccess);
        EXPECT_EQ(executeWrapperCmdBuf.sink.bufferBarriers[i].dstAccess, compiledCmdBuf.sink.bufferBarriers[i].dstAccess);
        EXPECT_EQ(executeWrapperCmdBuf.sink.bufferBarriers[i].offset, compiledCmdBuf.sink.bufferBarriers[i].offset);
        EXPECT_EQ(executeWrapperCmdBuf.sink.bufferBarriers[i].size, compiledCmdBuf.sink.bufferBarriers[i].size);
    }
}

TEST(RenderGraphCoreTest, RenderContextCanCopyTextureToBuffer)
{
    TestResourceFactory factory;
    TestCommandBuffer   cmdBuf;
    RenderGraphExecutor executor(factory);
    RenderGraph         graph;

    auto sharedImage = std::make_shared<TestImage>(ImageCreateInfo{
        .label         = "readback.src",
        .format        = EFormat::R8G8B8A8_UNORM,
        .extent        = {.width = 128, .height = 64, .depth = 1},
        .usage         = static_cast<EImageUsage::T>(EImageUsage::TransferSrc | EImageUsage::Sampled),
        .initialLayout = EImageLayout::ShaderReadOnlyOptimal,
    });
    auto sharedView = std::make_shared<TestImageView>(sharedImage, ImageViewCreateInfo{
        .label       = "readback.src.view",
        .aspectFlags = EImageAspect::Color,
        .levelCount  = 1,
        .layerCount  = 1,
    });
    const auto srcTexture = graph.importTexture(RGImportedTextureDesc{
        .desc = RGTextureDesc{
            .label  = "readback.src",
            .format = EFormat::R8G8B8A8_UNORM,
            .extent = Extent3D{128, 64, 1},
            .usage  = static_cast<EImageUsage::T>(EImageUsage::TransferSrc | EImageUsage::Sampled),
        },
        .importDesc = ImportedImageDesc{
            .label         = "readback.src",
            .nativeHandle  = static_cast<void*>(sharedImage->getHandle()),
            .format        = EFormat::R8G8B8A8_UNORM,
            .usage         = static_cast<EImageUsage::T>(EImageUsage::TransferSrc | EImageUsage::Sampled),
            .extent        = Extent3D{128, 64, 1},
            .initialLayout = EImageLayout::ShaderReadOnlyOptimal,
            .finalLayout   = EImageLayout::ShaderReadOnlyOptimal,
        },
        .resource = makeTestImageResource(sharedImage, sharedView),
    });

    TestBuffer importedDst(BufferCreateInfo{
        .label = "readback.dst",
        .usage = EBufferUsage::TransferDst,
        .size  = 128u * 64u * 4u,
    });
    const auto dstBuffer = graph.importBuffer(RGImportedBufferDesc{
        .desc = RGBufferDesc{
            .label = "readback.dst",
            .usage = EBufferUsage::TransferDst,
            .size  = 128u * 64u * 4u,
        },
        .buffer = &importedDst,
    });

    (void)graph.addPass(
        "readback-copy",
        [&](RGPassBuilder& pass) {
            pass.transferSrc(srcTexture);
            pass.transferDst(dstBuffer);
        },
        [&](RGRenderContext& ctx) {
            ctx.copyTextureToBuffer(srcTexture,
                                    dstBuffer,
                                    {BufferImageCopy{
                                        .bufferOffset      = 0,
                                        .bufferRowLength   = 0,
                                        .bufferImageHeight = 0,
                                        .imageSubresource  = {
                                            .aspectMask     = EImageAspect::Color,
                                            .mipLevel       = 0,
                                            .baseArrayLayer = 0,
                                            .layerCount     = 1,
                                        },
                                        .imageOffsetX      = 0,
                                        .imageOffsetY      = 0,
                                        .imageOffsetZ      = 0,
                                        .imageExtentWidth  = 128,
                                        .imageExtentHeight = 64,
                                        .imageExtentDepth  = 1,
                                    }});
        });

    ASSERT_TRUE(executor.execute(graph, cmdBuf.buffer));
    ASSERT_EQ(cmdBuf.sink.copyImageToBuffers.size(), 1u);
    EXPECT_EQ(cmdBuf.sink.copyImageToBuffers.front().srcLayout, EImageLayout::TransferSrc);
    ASSERT_EQ(cmdBuf.sink.copyImageToBuffers.front().regions.size(), 1u);
    EXPECT_EQ(cmdBuf.sink.copyImageToBuffers.front().regions.front().imageExtentWidth, 128u);
    EXPECT_EQ(cmdBuf.sink.copyImageToBuffers.front().regions.front().imageExtentHeight, 64u);
}

TEST(RenderGraphCoreTest, RenderContextHelpersDriveRenderingAndCopyCommands)
{
    TestResourceFactory factory;
    TestCommandBuffer   cmdBuf;
    RenderGraphExecutor executor(factory);
    RenderGraph         graph;

    const auto colorTarget = graph.createTexture(RGTextureDesc{
        .label  = "helper.target",
        .format = EFormat::R8G8B8A8_UNORM,
        .extent = Extent3D{64, 64, 1},
        .usage  = EImageUsage::ColorAttachment | EImageUsage::Sampled,
    });
    TestBuffer importedSrc(BufferCreateInfo{
        .label = "helper.src",
        .usage = EBufferUsage::TransferSrc,
        .size  = 32,
    });
    const auto srcBuffer = graph.importBuffer(RGImportedBufferDesc{
        .desc = RGBufferDesc{
            .label = "helper.src",
            .usage = EBufferUsage::TransferSrc,
            .size  = 32,
        },
        .buffer = &importedSrc,
    });
    const auto dstBuffer = graph.createBuffer(RGBufferDesc{
        .label = "helper.dst",
        .usage = EBufferUsage::TransferDst,
        .size  = 32,
    });

    (void)graph.addPass(
        "helper-pass",
        [&](RGPassBuilder& pass) {
            pass.useColorAttachment(colorTarget);
            pass.transferSrc(srcBuffer);
            pass.transferDst(dstBuffer);
        },
        [&](RGRenderContext& ctx) {
            ctx.beginColorRendering({
                .color = colorTarget,
                .renderArea = Rect2D{
                    .offset = glm::vec2{0.0f, 0.0f},
                    .extent = glm::vec2{64.0f, 64.0f},
                },
            });
            ctx.endRendering();
            ctx.copyBuffer(srcBuffer, dstBuffer, 32, 4, 8);
        });

    ASSERT_TRUE(executor.execute(graph, cmdBuf.buffer));
    EXPECT_EQ(cmdBuf.sink.beginRenderingCount, 1u);
    EXPECT_EQ(cmdBuf.sink.endRenderingCount, 1u);
    ASSERT_EQ(cmdBuf.sink.copyBuffers.size(), 1u);
    EXPECT_EQ(cmdBuf.sink.copyBuffers[0].size, 32u);
    EXPECT_EQ(cmdBuf.sink.copyBuffers[0].srcOffset, 4u);
    EXPECT_EQ(cmdBuf.sink.copyBuffers[0].dstOffset, 8u);
}

TEST(RenderGraphCoreTest, ExecutorBracketsEveryNamedPassThatRuns)
{
    TestResourceFactory factory;
    TestCommandBuffer   cmdBuf;
    RenderGraphExecutor executor(factory);
    RenderGraph         graph;

    const auto colorTarget = graph.createTexture(RGTextureDesc{
        .label  = "passes.target",
        .format = EFormat::R8G8B8A8_UNORM,
        .extent = Extent3D{64, 64, 1},
        .usage  = EImageUsage::ColorAttachment | EImageUsage::Sampled,
    });

    auto draw = [&](RGRenderContext& ctx) {
        ctx.beginColorRendering({
            .color     = colorTarget,
            .renderArea = Rect2D{.offset = glm::vec2{0.0f, 0.0f}, .extent = glm::vec2{64.0f, 64.0f}},
        });
        ctx.endRendering();
    };

    (void)graph.addPass(
        "shadow-pass",
        [&](RGPassBuilder& pass) { pass.useColorAttachment(colorTarget); },
        draw);
    // An unnamed pass gets no bracket: a pass with no name has no key to report
    // its time under.
    (void)graph.addPass(
        "",
        [&](RGPassBuilder& pass) { pass.useColorAttachment(colorTarget); },
        draw);
    // A pass with no execute body is never run, so it is never bracketed.
    (void)graph.addPass(
        "declared-only",
        [&](RGPassBuilder& pass) { pass.useColorAttachment(colorTarget); });

    ASSERT_TRUE(executor.execute(graph, cmdBuf.buffer));

    ASSERT_EQ(cmdBuf.sink.gpuPasses.size(), 1u);
    EXPECT_EQ(cmdBuf.sink.gpuPasses.front(), "shadow-pass");
    EXPECT_EQ(cmdBuf.sink.gpuPassEnds, cmdBuf.sink.gpuPasses.size());
}

TEST(RenderGraphCoreTest, RasterRenderingHelperSupportsOptionalDepthAttachment)
{
    TestResourceFactory factory;
    TestCommandBuffer   cmdBuf;
    RenderGraphExecutor executor(factory);
    RenderGraph         graph;

    const auto colorTarget = graph.createTexture(RGTextureDesc{
        .label  = "helper.color",
        .format = EFormat::R16G16B16A16_SFLOAT,
        .extent = Extent3D{128, 128, 1},
        .usage  = EImageUsage::ColorAttachment | EImageUsage::Sampled,
    });
    const auto depthTarget = graph.createTexture(RGTextureDesc{
        .label  = "helper.depth",
        .format = EFormat::D32_SFLOAT,
        .extent = Extent3D{128, 128, 1},
        .usage  = EImageUsage::DepthStencilAttachment | EImageUsage::Sampled,
    });

    (void)graph.addPass(
        "helper-raster-pass",
        [&](RGPassBuilder& pass) {
            pass.useColorAttachment(colorTarget);
            pass.useDepthAttachment(depthTarget);
        },
        [&](RGRenderContext& ctx) {
            ctx.beginRasterRendering({
                .renderArea = Rect2D{
                    .offset = glm::vec2{0.0f, 0.0f},
                    .extent = glm::vec2{128.0f, 128.0f},
                },
                .colors = {{
                    .color = colorTarget,
                }},
                .depth = RGRenderContext::DepthRenderingDesc{
                    .depth = depthTarget,
                    .loadOp = EAttachmentLoadOp::Load,
                    .storeOp = EAttachmentStoreOp::Store,
                    .finalLayout = EImageLayout::ShaderReadOnlyOptimal,
                },
            });
            ctx.endRendering();
        });

    ASSERT_TRUE(executor.execute(graph, cmdBuf.buffer));
    EXPECT_EQ(cmdBuf.sink.beginRenderingCount, 1u);
    EXPECT_EQ(cmdBuf.sink.endRenderingCount, 1u);
    EXPECT_TRUE(cmdBuf.sink.lastBeginRenderingHadDepth);
    EXPECT_EQ(cmdBuf.sink.lastDepthFinalLayout, EImageLayout::ShaderReadOnlyOptimal);
}

TEST(RenderGraphCoreTest, RasterRenderingHelperSupportsResolveAttachment)
{
    TestResourceFactory factory;
    TestCommandBuffer   cmdBuf;
    RenderGraphExecutor executor(factory);
    RenderGraph         graph;

    const auto colorTarget = graph.createTexture(RGTextureDesc{
        .label   = "helper.msaa.color",
        .format  = EFormat::R16G16B16A16_SFLOAT,
        .extent  = Extent3D{128, 128, 1},
        .samples = ESampleCount::Sample_4,
        .usage   = EImageUsage::ColorAttachment | EImageUsage::Sampled,
    });
    const auto resolveTarget = graph.createTexture(RGTextureDesc{
        .label  = "helper.resolve",
        .format = EFormat::R16G16B16A16_SFLOAT,
        .extent = Extent3D{128, 128, 1},
        .usage  = EImageUsage::ColorAttachment | EImageUsage::Sampled,
    });

    (void)graph.addPass(
        "helper-resolve-pass",
        [&](RGPassBuilder& pass) {
            pass.useColorAttachment(colorTarget);
            pass.useColorAttachment(resolveTarget);
        },
        [&](RGRenderContext& ctx) {
            ctx.beginRasterRendering({
                .renderArea = Rect2D{
                    .offset = glm::vec2{0.0f, 0.0f},
                    .extent = glm::vec2{128.0f, 128.0f},
                },
                .colors = {{
                    .color       = colorTarget,
                    .resolve     = resolveTarget,
                    .resolveMode = EResolveMode::Average,
                    .finalLayout = EImageLayout::ShaderReadOnlyOptimal,
                }},
            });
            ctx.endRendering();
        });

    ASSERT_TRUE(executor.execute(graph, cmdBuf.buffer));
    EXPECT_EQ(cmdBuf.sink.beginRenderingCount, 1u);
    EXPECT_EQ(cmdBuf.sink.endRenderingCount, 1u);
    EXPECT_TRUE(cmdBuf.sink.lastBeginRenderingHadResolve);
    EXPECT_EQ(cmdBuf.sink.lastResolveMode, EResolveMode::Average);
}

TEST(RenderGraphCoreTest, RasterRenderingHelperSupportsDepthOnlyPass)
{
    TestResourceFactory factory;
    TestCommandBuffer   cmdBuf;
    RenderGraphExecutor executor(factory);
    RenderGraph         graph;

    const auto depthTarget = graph.createTexture(RGTextureDesc{
        .label  = "shadow.depth",
        .format = EFormat::D32_SFLOAT,
        .extent = Extent3D{256, 256, 1},
        .usage  = EImageUsage::DepthStencilAttachment | EImageUsage::Sampled,
    });

    (void)graph.addPass(
        "shadow-depth-only",
        [&](RGPassBuilder& pass) {
            pass.useDepthAttachment(depthTarget);
        },
        [&](RGRenderContext& ctx) {
            ctx.beginRasterRendering({
                .renderArea = Rect2D{
                    .offset = glm::vec2{0.0f, 0.0f},
                    .extent = glm::vec2{256.0f, 256.0f},
                },
                .depth = RGRenderContext::DepthRenderingDesc{
                    .depth       = depthTarget,
                    .loadOp      = EAttachmentLoadOp::Clear,
                    .storeOp     = EAttachmentStoreOp::Store,
                    .finalLayout = EImageLayout::ShaderReadOnlyOptimal,
                },
            });
            ctx.endRendering();
        });

    ASSERT_TRUE(executor.execute(graph, cmdBuf.buffer));
    EXPECT_EQ(cmdBuf.sink.beginRenderingCount, 1u);
    EXPECT_EQ(cmdBuf.sink.endRenderingCount, 1u);
    EXPECT_TRUE(cmdBuf.sink.lastBeginRenderingHadDepth);
    EXPECT_EQ(cmdBuf.sink.lastDepthFinalLayout, EImageLayout::ShaderReadOnlyOptimal);
}

TEST(RenderGraphCoreTest, FrameUploadArenaSharesAlignedSlicesPerFlight)
{
    auto& deletionQueue = DeferredDeletionQueue::get();
    deletionQueue.flushAll();
    deletionQueue.init(/*framesInFlight=*/1);

    TestResourceFactory factory;
    FrameUploadArena   arena(factory, /*flightCount=*/2, /*initialCapacity=*/64);

    ASSERT_TRUE(arena.beginFlight(0, 1u));
    const auto first = arena.allocate(0, /*size=*/12, /*alignment=*/16);
    const auto second = arena.allocate(0, /*size=*/8, /*alignment=*/16);
    ASSERT_TRUE(first.has_value());
    ASSERT_TRUE(second.has_value());
    ASSERT_TRUE(first->valid());
    ASSERT_TRUE(second->valid());
    EXPECT_EQ(first->buffer.get(), second->buffer.get());
    EXPECT_EQ(first->offset, 0u);
    EXPECT_EQ(second->offset, 16u);
    EXPECT_EQ(arena.bytesUsed(0), 24u);
    EXPECT_EQ(arena.capacity(0), 64u);

    const auto descriptor = second->descriptor();
    EXPECT_EQ(descriptor.buffer, second->bufferHandle());
    EXPECT_EQ(descriptor.offset, 16u);
    EXPECT_EQ(descriptor.range, 8u);

    const uint32_t value = 42;
    EXPECT_TRUE(first->write(&value, sizeof(value)));
    EXPECT_FALSE(first->write(&value, 13u));

    ASSERT_TRUE(arena.beginFlight(1, 1u));
    const auto otherFlight = arena.allocate(1, /*size=*/4, /*alignment=*/16);
    ASSERT_TRUE(otherFlight.has_value());
    EXPECT_NE(otherFlight->buffer.get(), first->buffer.get());
    EXPECT_EQ(otherFlight->offset, 0u);
    EXPECT_EQ(arena.bytesUsed(1), 4u);

    ASSERT_TRUE(arena.beginFlight(0, 100u));
    const auto sameSubmission = arena.allocate(0, /*size=*/4, /*alignment=*/16);
    ASSERT_TRUE(sameSubmission.has_value());
    EXPECT_EQ(sameSubmission->buffer.get(), second->buffer.get());
    EXPECT_EQ(sameSubmission->offset, 0u);
    EXPECT_EQ(arena.bytesUsed(0), 4u);
    EXPECT_TRUE(arena.beginFlight(0, 100u));
    const auto appended = arena.allocate(0, /*size=*/4, /*alignment=*/16);
    ASSERT_TRUE(appended.has_value());
    EXPECT_EQ(appended->buffer.get(), sameSubmission->buffer.get());
    EXPECT_EQ(appended->offset, 16u);
    EXPECT_EQ(arena.bytesUsed(0), 20u);
    ASSERT_TRUE(arena.beginFlight(0, 101u));
}

TEST(RenderGraphCoreTest, FrameUploadArenaGrowsAndRetiresPreviousBacking)
{
    auto& deletionQueue = DeferredDeletionQueue::get();
    deletionQueue.flushAll();
    deletionQueue.init(/*framesInFlight=*/1);

    TestResourceFactory factory;
    FrameUploadArena   arena(factory, /*flightCount=*/1, /*initialCapacity=*/16);
    ASSERT_TRUE(arena.beginFlight(0, 1u));

    const auto first = arena.allocate(0, /*size=*/12, /*alignment=*/4);
    ASSERT_TRUE(first.has_value());
    EXPECT_EQ(arena.capacity(0), 16u);
    const auto oldBacking = first->buffer;

    const auto second = arena.allocate(0, /*size=*/12, /*alignment=*/4);
    ASSERT_TRUE(second.has_value());
    EXPECT_NE(second->buffer.get(), oldBacking.get());
    EXPECT_EQ(second->offset, 12u);
    EXPECT_EQ(arena.capacity(0), 32u);
    EXPECT_EQ(arena.bytesUsed(0), 24u);
    EXPECT_EQ(deletionQueue.pendingCount(), 1u);

    ASSERT_TRUE(arena.beginFlight(0, 2u));
    const auto afterReset = arena.allocate(0, /*size=*/4, /*alignment=*/16);
    ASSERT_TRUE(afterReset.has_value());
    EXPECT_EQ(afterReset->offset, 0u);
    EXPECT_EQ(afterReset->buffer.get(), second->buffer.get());

    EXPECT_FALSE(arena.allocate(1, 4, 4).has_value());
    EXPECT_FALSE(arena.allocate(0, 4, 0).has_value());
}

// A depth array written one layer at a time through per-layer imports and read
// whole through a second, array-wide import is ONE image. The graph has to order
// the read after every layer write even though no pass names the read handle as
// written. Keyed on the import handle, the reader had no edge at all and landed
// wherever Kahn's FIFO put it -- between cascade 1 and cascade 2 in the deferred
// path, so the far cascades were sampled from the previous frame.
TEST(RenderGraphCoreTest, CompileOrdersLayerWritesBeforeAnArrayReadOfTheSameImage)
{
    TestResourceFactory factory;
    auto image = std::make_shared<TestImage>(ImageCreateInfo{
        .label       = "cascades",
        .format      = EFormat::D32_SFLOAT,
        .extent      = {.width = 256, .height = 256, .depth = 1},
        .mipLevels   = 1,
        .arrayLayers = 4,
        .usage       = EImageUsage::DepthStencilAttachment | EImageUsage::Sampled,
    });
    const auto owner = makeTestImageResource(image);
    const auto layerView = [&](uint32_t layer, uint32_t count) {
        return factory.createImageView(image, ImageViewCreateInfo{
            .viewType       = count > 1 ? EImageViewType::View2DArray : EImageViewType::View2D,
            .aspectFlags    = EImageAspect::Depth,
            .baseMipLevel   = 0,
            .levelCount     = 1,
            .baseArrayLayer = layer,
            .layerCount     = count,
        });
    };

    RenderGraph graph;
    std::array<RGTextureHandle, 4> layers{};
    for (uint32_t layer = 0; layer < 4; ++layer) {
        layers[layer] = graph.importTexture(makeImportedTextureDesc(
            owner, layerView(layer, 1), std::format("cascade.{}", layer), EImageLayout::ShaderReadOnlyOptimal));
    }
    const auto whole = graph.importTexture(makeImportedTextureDesc(
        owner, layerView(0, 4), "cascades.array", EImageLayout::ShaderReadOnlyOptimal));

    // A short independent chain, so a FIFO order would reach the reader before
    // the long writer chain is done -- the shape of the deferred graph.
    const auto unrelated = graph.addPass("gbuffer", [](RGPassBuilder&) {});
    std::array<RGPassHandle, 4> writers{};
    std::optional<RGPassHandle> previous;
    for (uint32_t layer = 0; layer < 4; ++layer) {
        writers[layer] = graph.addPass(std::format("cascade-{}", layer), [&](RGPassBuilder& pass) {
            if (previous) pass.dependsOn(*previous);
            pass.useDepthAttachment(layers[layer]);
        });
        previous = writers[layer];
    }
    const auto reader = graph.addPass("light", [&](RGPassBuilder& pass) {
        pass.dependsOn(unrelated);
        pass.read(whole);
    });

    const auto compiled = graph.compile();
    ASSERT_TRUE(compiled.isValid());
    const auto position = [&](RGPassHandle pass) {
        return std::find(compiled.order.begin(), compiled.order.end(), pass) - compiled.order.begin();
    };
    for (uint32_t layer = 0; layer < 4; ++layer) {
        EXPECT_NE(std::find(compiled.dependencies.begin(), compiled.dependencies.end(),
                            RGDependencyEdge{writers[layer], reader}),
                  compiled.dependencies.end())
            << "no edge from cascade " << layer << " to the array read";
        EXPECT_LT(position(writers[layer]), position(reader)) << "cascade " << layer << " runs after the read";
    }
}

// The same image, different layers: a write to one layer says nothing about a
// read of another, so no edge may appear (the cascades of different Views and
// the spot slices rely on that to stay independent).
TEST(RenderGraphCoreTest, CompileKeepsDisjointLayersOfOneImageIndependent)
{
    TestResourceFactory factory;
    auto image = std::make_shared<TestImage>(ImageCreateInfo{
        .label       = "slices",
        .format      = EFormat::D32_SFLOAT,
        .extent      = {.width = 64, .height = 64, .depth = 1},
        .mipLevels   = 1,
        .arrayLayers = 2,
        .usage       = EImageUsage::DepthStencilAttachment | EImageUsage::Sampled,
    });
    const auto owner = makeTestImageResource(image);
    const auto slice = [&](uint32_t layer) {
        return factory.createImageView(image, ImageViewCreateInfo{
            .viewType       = EImageViewType::View2D,
            .aspectFlags    = EImageAspect::Depth,
            .levelCount     = 1,
            .baseArrayLayer = layer,
            .layerCount     = 1,
        });
    };

    RenderGraph graph;
    const auto first  = graph.importTexture(makeImportedTextureDesc(owner, slice(0), "slice.0", EImageLayout::ShaderReadOnlyOptimal));
    const auto second = graph.importTexture(makeImportedTextureDesc(owner, slice(1), "slice.1", EImageLayout::ShaderReadOnlyOptimal));
    const auto writer = graph.addPass("write-0", [&](RGPassBuilder& pass) { pass.useDepthAttachment(first); });
    const auto reader = graph.addPass("read-1", [&](RGPassBuilder& pass) { pass.read(second); });

    const auto compiled = graph.compile();
    ASSERT_TRUE(compiled.isValid());
    EXPECT_EQ(std::find(compiled.dependencies.begin(), compiled.dependencies.end(), RGDependencyEdge{writer, reader}),
              compiled.dependencies.end());
}

// Write-after-read through two imports of one image: a later writer must wait for
// the earlier reader, or it overwrites what the reader has not sampled yet.
TEST(RenderGraphCoreTest, CompileOrdersAWriteAfterAReadThroughAnotherImport)
{
    TestResourceFactory factory;
    auto image = std::make_shared<TestImage>(ImageCreateInfo{
        .label       = "shared",
        .format      = EFormat::D32_SFLOAT,
        .extent      = {.width = 64, .height = 64, .depth = 1},
        .mipLevels   = 1,
        .arrayLayers = 2,
        .usage       = EImageUsage::DepthStencilAttachment | EImageUsage::Sampled,
    });
    const auto owner = makeTestImageResource(image);
    const auto view = [&](uint32_t layer, uint32_t count) {
        return factory.createImageView(image, ImageViewCreateInfo{
            .viewType       = count > 1 ? EImageViewType::View2DArray : EImageViewType::View2D,
            .aspectFlags    = EImageAspect::Depth,
            .levelCount     = 1,
            .baseArrayLayer = layer,
            .layerCount     = count,
        });
    };

    RenderGraph graph;
    const auto whole = graph.importTexture(makeImportedTextureDesc(owner, view(0, 2), "whole", EImageLayout::ShaderReadOnlyOptimal));
    const auto layer = graph.importTexture(makeImportedTextureDesc(owner, view(1, 1), "layer.1", EImageLayout::ShaderReadOnlyOptimal));
    const auto reader = graph.addPass("read", [&](RGPassBuilder& pass) { pass.read(whole); });
    const auto writer = graph.addPass("write", [&](RGPassBuilder& pass) { pass.useDepthAttachment(layer); });

    const auto compiled = graph.compile();
    ASSERT_TRUE(compiled.isValid());
    EXPECT_NE(std::find(compiled.dependencies.begin(), compiled.dependencies.end(), RGDependencyEdge{reader, writer}),
              compiled.dependencies.end());
}

} // namespace ya
