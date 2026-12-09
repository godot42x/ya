// FAssetFile::writeToFile must reach the filesystem through the VFS door (the same saveToFile every asset write
// uses) and must keep its byte layout: just the MAGIC_NUMBER prefix (the old raw stream wrote exactly those bytes).
#include "Core/System/VirtualFileSystem.h"
#include "GameEditor/Resource/AssetFile.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

namespace ya
{

TEST(AssetFileWriteTest, WritesMagicPrefixThroughVfs)
{
    if (VirtualFileSystem::get() == nullptr) {
        VirtualFileSystem::init();
    }
    const std::string path = "/tmp/ya-asset-file-write-test.bin";

    FAssetFile file(path);
    file.fileType = "texture";
    ASSERT_TRUE(file.writeToFile());

    std::string bytes;
    ASSERT_TRUE(VirtualFileSystem::get()->readFileToString(path, bytes));
    ASSERT_EQ(bytes.size(), sizeof(uint32_t));
    uint32_t magic = 0;
    std::memcpy(&magic, bytes.data(), sizeof(magic));
    EXPECT_EQ(magic, FAssetFile::MAGIC_NUMBER);

    std::remove(path.c_str());
}

} // namespace ya
