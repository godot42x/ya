// decodeTextureToMemory now reads the source through the VFS door and hands the bytes to stbi_load*_from_memory.
// stb's filename loader does exactly the same thing internally (fopen -> read the whole file -> the same image
// decoder), so the decoded pixels are identical as long as the bytes we read are identical. These cases pin that:
// the VFS read of the real LDR and HDR fixtures equals the raw file bytes the old stb open would have consumed.
#include "Core/System/VirtualFileSystem.h"
#include "TestSource.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

namespace ya
{
namespace
{

std::string readRawFile(const std::string& absolutePath)
{
    // ya-lint: allow-vfs equivalence reference: the exact bytes the legacy stbi_load(filename) open consumed
    std::ifstream in(absolutePath, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

void expectVfsReadMatchesRawFile(const std::string& relative)
{
    if (VirtualFileSystem::get() == nullptr) {
        VirtualFileSystem::init();
    }
    const std::string absolute = (ya::test::repoRoot() / relative).string();
    std::string       viaVfs;
    ASSERT_TRUE(VirtualFileSystem::get()->readFileToString(absolute, viaVfs)) << absolute;
    const std::string raw = readRawFile(absolute);
    ASSERT_FALSE(raw.empty()) << absolute;
    EXPECT_EQ(viaVfs.size(), raw.size()) << absolute;
    EXPECT_TRUE(viaVfs == raw) << absolute;
}

} // namespace

TEST(AssetTextureSourceReadTest, LdrFixtureReadsIdenticalBytesThroughVfs)
{
    expectVfsReadMatchesRawFile("Engine/Content/TestTextures/block.png");
}

TEST(AssetTextureSourceReadTest, HdrFixtureReadsIdenticalBytesThroughVfs)
{
    expectVfsReadMatchesRawFile("Engine/ThirdParty/LearnOpenGL/resources/textures/hdr/newport_loft.hdr");
}

} // namespace ya
