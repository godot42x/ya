// A fit-width image reports a height from the width it is given, so a host that tiles by
// width (a wrap column) gets the texture's own aspect instead of a height it guessed.

#include "GUI/Widgets/Controls/Image.h"
#include "RHI/Core/Image.h"
#include "RHI/Core/Texture.h"

#include <gtest/gtest.h>

namespace ya::test
{
namespace
{

struct SizedImage final : IImage
{
    SizedImage(uint32_t width, uint32_t height)
        : _width(width)
        , _height(height)
    {
    }

    ImageHandle     getHandle() const override { return {}; }
    uint32_t        getWidth() const override { return _width; }
    uint32_t        getHeight() const override { return _height; }
    EFormat::T      getFormat() const override { return EFormat::R8G8B8A8_UNORM; }
    uint32_t        getMipLevels() const override { return 1; }
    uint32_t        getArrayLayers() const override { return 1; }
    EImageUsage::T  getUsage() const override { return EImageUsage::Sampled; }
    EImageLayout::T getCompatibilityLayout() const override { return EImageLayout::ShaderReadOnlyOptimal; }
    void            setDebugName(const std::string&) override {}

    uint32_t _width  = 0;
    uint32_t _height = 0;
};

struct NullImageView final : IImageView
{
    ImageViewHandle getHandle() const override { return {}; }
    void            setDebugName(const std::string&) override {}
};

std::shared_ptr<Texture> makeTexture(uint32_t width, uint32_t height)
{
    return Texture::from(wrapImageResource(std::make_shared<SizedImage>(width, height), std::make_shared<NullImageView>(), "fit-width-test"));
}

} // namespace

TEST(ImageFitWidthTest, HeightFollowsTheTextureRatioAtTheGivenWidth)
{
    UIImage image("Preview");
    image.setTexture(makeTexture(1600, 900));   // 16:9
    image.setFitWidth(true);

    EXPECT_FLOAT_EQ(image.computeDesiredSizeForWidth(400.0f).x, 400.0f);
    EXPECT_FLOAT_EQ(image.computeDesiredSizeForWidth(400.0f).y, 225.0f);
    EXPECT_FLOAT_EQ(image.computeDesiredSizeForWidth(800.0f).x, 800.0f);
    EXPECT_FLOAT_EQ(image.computeDesiredSizeForWidth(800.0f).y, 450.0f);

    image.setTexture(makeTexture(1024, 1024));   // 1:1, the shape a shadow cascade has
    EXPECT_FLOAT_EQ(image.computeDesiredSizeForWidth(400.0f).y, 400.0f);
    EXPECT_FLOAT_EQ(image.computeDesiredSizeForWidth(800.0f).y, 800.0f);
}

TEST(ImageFitWidthTest, WithoutATextureThePlainMeasureStands)
{
    UIImage image("Preview");
    image.setFitWidth(true);

    // No texture means no ratio: guessing one would draw the wrong height, so the
    // element keeps the measure it had before the switch was flipped.
    const glm::vec2 plain = image.computeDesiredSize();
    EXPECT_FLOAT_EQ(image.computeDesiredSizeForWidth(400.0f).x, plain.x);
    EXPECT_FLOAT_EQ(image.computeDesiredSizeForWidth(400.0f).y, plain.y);
    EXPECT_FLOAT_EQ(image.computeIntrinsicSize().x, plain.x);
    EXPECT_FLOAT_EQ(image.computeIntrinsicSize().y, plain.y);
}

TEST(ImageFitWidthTest, OffByDefaultSoAuthoredImagesKeepTheirSize)
{
    UIImage image("Preview");
    image.setTexture(makeTexture(1600, 900));

    EXPECT_FALSE(image.fitsWidth());
    EXPECT_FLOAT_EQ(image.computeDesiredSizeForWidth(400.0f).x, 0.0f);
    EXPECT_FLOAT_EQ(image.computeDesiredSizeForWidth(400.0f).y, 0.0f);
}

} // namespace ya::test
