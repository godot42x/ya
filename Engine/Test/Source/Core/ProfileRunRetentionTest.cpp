#include "Core/Profiling/Instrumentor.h"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>

namespace ya
{
namespace
{

class TempProfileDir
{
  public:
    TempProfileDir()
    {
        static std::atomic<uint32_t> counter{0};
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        _path = std::filesystem::temp_directory_path() /
                ("ya-profile-retention-" + std::to_string(stamp) + "-" + std::to_string(counter.fetch_add(1)));
        std::filesystem::create_directories(_path);
    }

    ~TempProfileDir() { std::filesystem::remove_all(_path); }

    TempProfileDir(const TempProfileDir&)            = delete;
    TempProfileDir& operator=(const TempProfileDir&) = delete;

    [[nodiscard]] const std::filesystem::path& path() const { return _path; }

  private:
    std::filesystem::path _path;
};

std::filesystem::path createFile(const std::filesystem::path& directory, const std::string& name, size_t bytes,
                                 int minutesAgo)
{
    const std::filesystem::path path = directory / name;
    {
        std::ofstream out(path, std::ios::binary);
        const std::string payload(bytes, 'x');
        out.write(payload.data(), static_cast<std::streamsize>(payload.size()));
    }
    std::filesystem::last_write_time(path, std::filesystem::file_time_type::clock::now() -
                                             std::chrono::minutes(minutesAgo));
    return path;
}

std::string runName(int index)
{
    return "session-20261130-120000-" + std::to_string(index) + ".cpu.speedscope.json";
}

size_t countRunFiles(const std::filesystem::path& directory)
{
    size_t count = 0;
    for (const auto& entry : std::filesystem::directory_iterator(directory)) {
        if (entry.path().filename().string().ends_with(".cpu.speedscope.json")) {
            ++count;
        }
    }
    return count;
}

} // namespace

TEST(ProfileRunRetentionTest, KeepsTheNewestTwentyRuns)
{
    TempProfileDir dir;
    std::filesystem::path oldest;
    for (int index = 0; index < 25; ++index) {
        const auto path = createFile(dir.path(), runName(index), 64, 24 - index);
        if (index == 0) {
            oldest = path;
        }
    }

    EXPECT_EQ(profiling::pruneProfileRuns(dir.path(), profiling::kProfileRunsKept, profiling::kProfileRunBytesKept), 5u);
    EXPECT_EQ(countRunFiles(dir.path()), 20u);
    EXPECT_FALSE(std::filesystem::exists(oldest)) << "the five oldest runs are the ones that go";
    EXPECT_TRUE(std::filesystem::exists(dir.path() / runName(24))) << "the newest run survives";
}

TEST(ProfileRunRetentionTest, DeletesRunsUntilTheByteBudgetHolds)
{
    TempProfileDir dir;
    for (int index = 0; index < 5; ++index) {
        createFile(dir.path(), runName(index), 400, 4 - index);
    }

    EXPECT_EQ(profiling::pruneProfileRuns(dir.path(), 20, 1000), 3u);
    EXPECT_EQ(countRunFiles(dir.path()), 2u) << "two 400-byte runs fit in 1000 bytes, a third does not";
    EXPECT_TRUE(std::filesystem::exists(dir.path() / runName(4)));
    EXPECT_TRUE(std::filesystem::exists(dir.path() / runName(3)));
}

TEST(ProfileRunRetentionTest, LeavesUnrelatedFilesAndSmallSetsAlone)
{
    TempProfileDir dir;
    createFile(dir.path(), runName(0), 64, 3);
    createFile(dir.path(), runName(1), 64, 2);
    createFile(dir.path(), runName(2), 64, 1);
    const auto notes  = createFile(dir.path(), "notes.txt", 32, 9);
    const auto latest = createFile(dir.path(), "profile-latest.speedscope.json", 64, 0);
    const auto other  = createFile(dir.path(), "frame.speedscope.json", 64, 0);

    EXPECT_EQ(profiling::pruneProfileRuns(dir.path(), profiling::kProfileRunsKept, profiling::kProfileRunBytesKept), 0u);
    EXPECT_TRUE(std::filesystem::exists(notes)) << "the cleanup only touches the profiler's own run names";
    EXPECT_TRUE(std::filesystem::exists(latest));
    EXPECT_TRUE(std::filesystem::exists(other));
    EXPECT_EQ(countRunFiles(dir.path()), 3u);
}

TEST(ProfileRunRetentionTest, KeepsTheNewestRunEvenWhenItAloneExceedsTheBudget)
{
    TempProfileDir dir;
    createFile(dir.path(), runName(0), 5000, 1);
    createFile(dir.path(), runName(1), 5000, 0);

    EXPECT_EQ(profiling::pruneProfileRuns(dir.path(), 20, 100), 1u);
    EXPECT_TRUE(std::filesystem::exists(dir.path() / runName(1))) << "the newest run is the one being replaced next time";
}

TEST(ProfileRunRetentionTest, MissingDirectoryIsNotAnError)
{
    TempProfileDir dir;
    EXPECT_EQ(profiling::pruneProfileRuns(dir.path() / "missing", profiling::kProfileRunsKept, profiling::kProfileRunBytesKept), 0u);
}

} // namespace ya
