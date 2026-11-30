#include "Render3D/Common/SceneSkinningCache.h"
#include "Render3D/SceneRenderData.h"

#include <gtest/gtest.h>

#include <array>
#include <cstring>
#include <vector>

namespace ya
{

namespace
{

/// A palette whose every element is distinct and whose columns are not rows: the only way to tell a
/// column-major packing from a transposed one after the bytes have been copied.
RenderSkinningPalette distinctPalette()
{
    RenderSkinningPalette palette;
    glm::mat4&            matrix = palette.boneMatrices[0];
    for (int column = 0; column < 4; ++column) {
        for (int row = 0; row < 4; ++row) {
            matrix[column][row] = static_cast<float>(column * 10 + row);
        }
    }
    return palette;
}

} // namespace

/// The palette image is the palette's memory, read a texel at a time: `Common/Skinning.slang` indexes
/// x = boneID * 4 + column and y = palette index, so texel `bone * 4 + c` has to be column `c`.
TEST(SkinningTexelLayout, OnePaletteOneRowOfFourTexelsPerMatrix)
{
    EXPECT_EQ(kSkinningTexelWidth, static_cast<uint32_t>(MAX_BONE_COUNT) * 4);
    EXPECT_EQ(sizeof(RenderSkinningPalette), static_cast<std::size_t>(MAX_BONE_COUNT) * 4 * 16);
}

TEST(SkinningTexelLayout, TexelsAreTheMatrixsColumnsInMemoryOrder)
{
    const RenderSkinningPalette palette = distinctPalette();
    std::array<float, MAX_BONE_COUNT * 4 * 4> texels{};
    std::memcpy(texels.data(), &palette.boneMatrices[0][0], sizeof(palette.boneMatrices[0]));

    for (int column = 0; column < 4; ++column) {
        for (int row = 0; row < 4; ++row) {
            const std::size_t at = static_cast<std::size_t>(column) * 4 + row;
            EXPECT_EQ(texels[at], palette.boneMatrices[0][column][row])
                << "texel column " << column << " row " << row;
            EXPECT_EQ(texels[at], static_cast<float>(column * 10 + row));
        }
    }
}

/// The transpose is the failure this layout exists to make impossible to miss: a packing that wrote
/// rows would produce exactly these values, and the windowed test's picture would move with it.
TEST(SkinningTexelLayout, ReadingRowsInsteadWouldGiveDifferentValues)
{
    const RenderSkinningPalette palette = distinctPalette();
    std::array<float, MAX_BONE_COUNT * 4 * 4> texels{};
    std::memcpy(texels.data(), &palette.boneMatrices[0][0], sizeof(palette.boneMatrices[0]));

    EXPECT_EQ(texels[1], 1.0f); // column 0, row 1
    EXPECT_NE(texels[1], palette.boneMatrices[0][1][0]); // row 1, column 0: 10.0
}

} // namespace ya
