// A texture page is a 2D array, and a page of ONE texture is its common shape -- so the RHI has to
// be able to say "array storage" at one layer. `arrayLayers > 1` already allocates an array; these
// tests pin the intent that a page must still be an array when only one layer exists.

#include "RHI/Core/Image.h"
#include "RHI/Core/ImageResource.h"
#include "RHI/Core/RenderResourceFactory.h"
#include "RHI/RenderDefines.h"

#include <gtest/gtest.h>

namespace ya
{
namespace
{

class StubImage final : public IImage
{
  public:
    explicit StubImage(const ImageCreateInfo& desc)
        : _desc(desc)
    {
    }

    [[nodiscard]] ImageHandle getHandle() const override
    {
        return ImageHandle{reinterpret_cast<void*>(0x1)};
    }
    [[nodiscard]] uint32_t getWidth() const override { return _desc.extent.width; }
    [[nodiscard]] uint32_t getHeight() const override { return _desc.extent.height; }
    [[nodiscard]] EFormat::T getFormat() const override { return _desc.format; }
    [[nodiscard]] uint32_t getMipLevels() const override { return _desc.mipLevels; }
    [[nodiscard]] uint32_t getArrayLayers() const override { return _desc.arrayLayers; }
    [[nodiscard]] EImageUsage::T getUsage() const override { return _desc.usage; }
    [[nodiscard]] EImageLayout::T getCompatibilityLayout() const override { return _desc.initialLayout; }
    void setDebugName(const std::string& name) override { _desc.label = name; }

  private:
    ImageCreateInfo _desc;
};

class StubImageView final : public IImageView
{
  public:
    StubImageView(std::shared_ptr<IImage> image, const ImageViewCreateInfo& desc)
    {
        _image            = image.get();
        _subresourceRange = ImageSubresourceRange{
            .aspectMask     = desc.aspectFlags,
            .baseMipLevel   = desc.baseMipLevel,
            .levelCount     = desc.levelCount,
            .baseArrayLayer = desc.baseArrayLayer,
            .layerCount     = desc.layerCount,
        };
    }

    [[nodiscard]] ImageViewHandle getHandle() const override
    {
        return ImageViewHandle{reinterpret_cast<void*>(0x2)};
    }
    [[nodiscard]] EFormat::T getFormat() const override
    {
        return _image ? _image->getFormat() : EFormat::Undefined;
    }
    void setDebugName(const std::string&) override {}
};

/// Records the specs createImageResource hands down, so the test reads the shape the RHI will
/// actually create instead of re-deriving it.
class RecordingFactory final : public IRenderResourceFactory
{
  public:
    ImageCreateInfo     imageDesc;
    ImageViewCreateInfo viewDesc;

    std::shared_ptr<IBuffer> createBuffer(const BufferCreateInfo&) override { return nullptr; }
    std::shared_ptr<Sampler> createSampler(const SamplerDesc&) override { return nullptr; }

    std::shared_ptr<IImage> createImage(const ImageCreateInfo& desc) override
    {
        imageDesc = desc;
        return std::make_shared<StubImage>(desc);
    }

    std::shared_ptr<IImage> importImage(const ImportedImageDesc&) override { return nullptr; }

    std::shared_ptr<IImageView> createImageView(std::shared_ptr<IImage>    image,
                                                const ImageViewCreateInfo& desc) override
    {
        viewDesc = desc;
        return std::make_shared<StubImageView>(std::move(image), desc);
    }
};

ImageResourceCreateInfo pageCreateInfo(uint32_t layers, bool isArrayTexture)
{
    return ImageResourceCreateInfo{
        .label          = "Test.Page",
        .width          = 64,
        .height         = 64,
        .usage          = static_cast<EImageUsage::T>(EImageUsage::Sampled | EImageUsage::TransferDst),
        .layerCount     = layers,
        .isArrayTexture = isArrayTexture,
    };
}

} // namespace

TEST(TexturePageResourceTest, OneLayerArrayStaysAnArrayAtCreation)
{
    RecordingFactory factory;
    const auto       resource = createImageResource(factory, pageCreateInfo(1, true));
    ASSERT_NE(resource, nullptr);

    EXPECT_TRUE(factory.imageDesc.isArrayTexture);
    EXPECT_EQ(factory.imageDesc.arrayLayers, 1u);
    EXPECT_EQ(factory.viewDesc.viewType, EImageViewType::View2DArray);
    EXPECT_EQ(factory.viewDesc.layerCount, 1u);
    EXPECT_TRUE(resource->getDesc().image.isArrayTexture);
}

TEST(TexturePageResourceTest, OneLayerWithoutIntentStaysAPlainTwoDTexture)
{
    RecordingFactory factory;
    const auto       resource = createImageResource(factory, pageCreateInfo(1, false));
    ASSERT_NE(resource, nullptr);

    EXPECT_FALSE(factory.imageDesc.isArrayTexture);
    EXPECT_EQ(factory.viewDesc.viewType, EImageViewType::View2D);
}

TEST(TexturePageResourceTest, SixLayersCanBeAPageInsteadOfACube)
{
    RecordingFactory factory;
    const auto       resource = createImageResource(factory, pageCreateInfo(6, true));
    ASSERT_NE(resource, nullptr);

    EXPECT_EQ(factory.viewDesc.viewType, EImageViewType::View2DArray);
    EXPECT_EQ(factory.imageDesc.flags & EImageCreateFlag::CubeCompatible, 0u)
        << "six layers used to imply a cube; a six-layer page must be able to say array, not cube";
}

TEST(TexturePageResourceTest, SixLayersWithoutIntentStillResolveToACube)
{
    RecordingFactory factory;
    const auto       resource = createImageResource(factory, pageCreateInfo(6, false));
    ASSERT_NE(resource, nullptr);

    EXPECT_EQ(factory.viewDesc.viewType, EImageViewType::ViewCube);
    EXPECT_NE(factory.imageDesc.flags & EImageCreateFlag::CubeCompatible, 0u);
}

} // namespace ya
