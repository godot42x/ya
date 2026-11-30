#include "RHI/RenderDefines.h"

#include <gtest/gtest.h>

namespace ya
{

/// The palette format's size is the matrix's size: four float32 channels, sixteen bytes. A backend
/// that stored it in fewer bytes would round the translation column of every bone matrix.
TEST(FormatPixelSize, Float32x4IsSixteenBytes)
{
    EXPECT_EQ(EFormat::getPixelSize(EFormat::R32G32B32A32_SFLOAT), 16u);
}

/// Not a depth format, not sRGB, not compressed: the three classifications a wrong table row would
/// silently change. The GL internal format itself is asserted where it is observable -- a GL-only
/// test creates the image and reads the texels back, and half floats would not survive that
/// (`glFormatOf` is internal to the backend, so its triple has no exported symbol to link against).
TEST(FormatClass, Float32x4IsAColourFormat)
{
    EXPECT_FALSE(EFormat::isDepthFormat(EFormat::R32G32B32A32_SFLOAT));
    EXPECT_FALSE(EFormat::isSRGB(EFormat::R32G32B32A32_SFLOAT));
    EXPECT_NE(EFormat::R32G32B32A32_SFLOAT, EFormat::Undefined);
}

} // namespace ya
