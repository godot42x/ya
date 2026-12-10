// The pipeline cache blob store: the driver-free half of the warm start. The
// driver decides whether a blob is usable; this layer decides which bytes are
// handed to it, and leaves nothing behind that a later run could mistake for a
// cache.

#include "RHI/Backend/Vulkan/PipelineCacheStore.h"

#include <gtest/gtest.h>

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace
{
using namespace ya::rhi;

class TempCacheDir
{
  public:
    TempCacheDir()
    {
        static std::atomic<uint32_t> counter{0};
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        _path = std::filesystem::temp_directory_path() /
                ("ya-pipeline-cache-" + std::to_string(stamp) + "-" +
                 std::to_string(counter.fetch_add(1)));
        std::filesystem::create_directories(_path);
    }

    ~TempCacheDir() { std::filesystem::remove_all(_path); }

    TempCacheDir(const TempCacheDir&)            = delete;
    TempCacheDir& operator=(const TempCacheDir&) = delete;

    [[nodiscard]] const std::filesystem::path& path() const { return _path; }

  private:
    std::filesystem::path _path;
};

std::array<uint8_t, 16> makeUuid(uint8_t first)
{
    std::array<uint8_t, 16> uuid{};
    uuid[0] = first;
    return uuid;
}

std::vector<uint8_t> bytesOf(size_t count, uint8_t seed = 0x5a)
{
    std::vector<uint8_t> data(count);
    for (size_t index = 0; index < count; ++index) {
        data[index] = static_cast<uint8_t>(seed + index);
    }
    return data;
}

void writeRaw(const std::filesystem::path& path, const std::vector<uint8_t>& data)
{
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
}

size_t countFiles(const std::filesystem::path& directory)
{
    size_t count = 0;
    for (const auto& entry : std::filesystem::directory_iterator(directory)) {
        if (entry.is_regular_file()) {
            ++count;
        }
    }
    return count;
}
} // namespace

TEST(PipelineCacheStoreTest, BlobFileNameCarriesTheDriverAndTheShape)
{
    const std::string name = pipeline_cache::blobFileName(makeUuid(0xab), "00000000000000ff");
    EXPECT_EQ(name.substr(0, 14), "pipelineCache-");
    EXPECT_EQ(name.substr(14, 2), "ab");
    EXPECT_TRUE(name.ends_with("-00000000000000ff.bin"));
}

TEST(PipelineCacheStoreTest, TwoShapesDoNotShareAName)
{
    // The driver's key leaves out a binding's descriptor type, so the shape has to
    // be in the name: one blob for two shapes is how a static-layout pipeline came
    // back for a dynamic-layout one.
    const std::span<const uint8_t> uuid = makeUuid(0xab);
    EXPECT_NE(pipeline_cache::blobFileName(uuid, "0000000000000001"),
              pipeline_cache::blobFileName(uuid, "0000000000000002"));
}

TEST(PipelineCacheStoreTest, ReadOfAMissingFileIsEmpty)
{
    TempCacheDir dir;
    EXPECT_TRUE(pipeline_cache::readBlob(dir.path(), "pipelineCache-missing.bin").empty());
}

TEST(PipelineCacheStoreTest, WriteThenReadRoundTripsTheBytes)
{
    TempCacheDir dir;
    const std::vector<uint8_t> data = bytesOf(10395);
    ASSERT_TRUE(pipeline_cache::writeBlob(dir.path(), "pipelineCache-aa.bin", data));
    const std::vector<uint8_t> read = pipeline_cache::readBlob(dir.path(), "pipelineCache-aa.bin");
    EXPECT_EQ(read, data);
    EXPECT_FALSE(std::filesystem::exists(dir.path() / "pipelineCache-aa.bin.tmp"))
        << "the write goes through a temporary file and leaves none behind";
}

TEST(PipelineCacheStoreTest, HeaderOnlyBlobsAreNotWritten)
{
    TempCacheDir dir;
    const std::string name = "pipelineCache-aa.bin";
    ASSERT_TRUE(pipeline_cache::writeBlob(dir.path(), name, bytesOf(4096)));
    EXPECT_FALSE(pipeline_cache::writeBlob(dir.path(), name, bytesOf(36)))
        << "36 bytes is a header, not a cache";
    EXPECT_FALSE(std::filesystem::exists(dir.path() / name))
        << "a stale warm-looking file is worse than none";
}

TEST(PipelineCacheStoreTest, WritingReplacesBlobsForOtherDrivers)
{
    TempCacheDir dir;
    ASSERT_TRUE(pipeline_cache::writeBlob(dir.path(), "pipelineCache-old.bin", bytesOf(4096)));
    ASSERT_TRUE(pipeline_cache::writeBlob(dir.path(), "pipelineCache-new.bin", bytesOf(2048)));
    EXPECT_FALSE(std::filesystem::exists(dir.path() / "pipelineCache-old.bin"));
    EXPECT_TRUE(std::filesystem::exists(dir.path() / "pipelineCache-new.bin"));
}

TEST(PipelineCacheStoreTest, WritesLeaveUnrelatedFilesAlone)
{
    TempCacheDir dir;
    writeRaw(dir.path() / "notes.txt", bytesOf(16));
    ASSERT_TRUE(pipeline_cache::writeBlob(dir.path(), "pipelineCache-aa.bin", bytesOf(1024)));
    EXPECT_TRUE(std::filesystem::exists(dir.path() / "notes.txt"));
    EXPECT_EQ(countFiles(dir.path()), 2u);
}

TEST(PipelineCacheStoreTest, ReadRefusesAnOversizedBlob)
{
    TempCacheDir dir;
    writeRaw(dir.path() / "pipelineCache-aa.bin", bytesOf(600));
    EXPECT_TRUE(pipeline_cache::readBlob(dir.path(), "pipelineCache-aa.bin", 100).empty());
    EXPECT_EQ(pipeline_cache::readBlob(dir.path(), "pipelineCache-aa.bin", 1000).size(), 600u);
}

TEST(PipelineCacheStoreTest, ReadPassesCorruptBytesThrough)
{
    TempCacheDir dir;
    const std::vector<uint8_t> garbage = bytesOf(336, 0x11);
    writeRaw(dir.path() / "pipelineCache-aa.bin", garbage);
    EXPECT_EQ(pipeline_cache::readBlob(dir.path(), "pipelineCache-aa.bin"), garbage)
        << "the file layer does not guess: a blob the driver will reject still has to reach it";
}

TEST(PipelineCacheStoreTest, CollectDataUsesTheSizeTheSecondCallReports)
{
    size_t calls = 0;
    const std::vector<uint8_t> data = pipeline_cache::collectData(
        [&calls](size_t& size, void* bytes) {
            ++calls;
            if (bytes == nullptr) {
                size = 8;
                return true;
            }
            size = 3;
            auto* out = static_cast<uint8_t*>(bytes);
            out[0] = 1;
            out[1] = 2;
            out[2] = 3;
            return true;
        });
    EXPECT_EQ(calls, 2u) << "size query, then fill";
    EXPECT_EQ(data, (std::vector<uint8_t>{1, 2, 3})) << "the cache may shrink between the two calls";
}

TEST(PipelineCacheStoreTest, CollectDataStopsWhenTheSizeQueryFails)
{
    size_t calls = 0;
    const std::vector<uint8_t> data = pipeline_cache::collectData(
        [&calls](size_t&, void*) {
            ++calls;
            return false;
        });
    EXPECT_TRUE(data.empty());
    EXPECT_EQ(calls, 1u) << "no fill call after a failed size query";
}
