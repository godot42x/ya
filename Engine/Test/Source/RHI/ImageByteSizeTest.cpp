#include <gtest/gtest.h>

#include "RHI/RenderDefines.h"

namespace ya
{

// A mip chain is every level, not the base level times a guess.
TEST(ImageByteSizeTest, SumsEveryMipLevel)
{
    EXPECT_EQ(EFormat::getImageByteSize(EFormat::R8G8B8A8_UNORM, 4, 4, 1, 3, 1, 1), 84u);
    EXPECT_EQ(EFormat::getImageByteSize(EFormat::R8G8B8A8_UNORM, 4, 4, 1, 1, 1, 1), 64u);
}

// Block-compressed levels are counted in whole blocks: 64x64 BC1 is 16x16 blocks of 8 bytes,
// an ASTC 8x8 one is 8x8 blocks of 16.
TEST(ImageByteSizeTest, BlockCompressedLevelsCountWholeBlocks)
{
    EXPECT_EQ(EFormat::getImageByteSize(EFormat::BC1_RGBA_UNORM_BLOCK, 64, 64, 1, 1, 1, 1), 2048u);
    EXPECT_EQ(EFormat::getImageByteSize(EFormat::ASTC_8x8_UNORM_BLOCK, 64, 64, 1, 1, 1, 1), 1024u);
}

TEST(ImageByteSizeTest, ArrayLayersAndSamplesMultiplyTheStorage)
{
    EXPECT_EQ(EFormat::getImageByteSize(EFormat::R8G8B8A8_UNORM, 2, 2, 1, 1, 6, 1), 96u);
    EXPECT_EQ(EFormat::getImageByteSize(EFormat::R8G8B8A8_UNORM, 2, 2, 1, 1, 1, 4), 64u);
    EXPECT_EQ(EFormat::getImageByteSize(EFormat::R8G8B8A8_UNORM, 2, 2, 3, 1, 1, 1), 48u);
}

TEST(ImageByteSizeTest, AnUndefinedFormatIsNotCounted)
{
    EXPECT_EQ(EFormat::getImageByteSize(EFormat::Undefined, 16, 16, 1, 1, 1, 1), 0u);
}

} // namespace ya
