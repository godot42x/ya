#include "Core/Os/File.h"

#include <gtest/gtest.h>

#include <atomic>
#include <filesystem>
#include <fstream>
#include <string>

namespace ya
{
namespace
{
namespace fs = std::filesystem;

std::atomic<uint64_t> g_dirCounter{0};

class FileAtomicsTest : public ::testing::Test
{
  protected:
    void SetUp() override
    {
        root = fs::temp_directory_path() /
               ("ya-file-atomics-" + std::to_string(g_dirCounter.fetch_add(1, std::memory_order_relaxed)));
        std::error_code ec;
        fs::remove_all(root, ec);
        ASSERT_TRUE(fs::create_directories(root, ec)) << ec.message();
    }
    void TearDown() override
    {
        std::error_code ignored;
        fs::remove_all(root, ignored);
    }

    std::size_t countStageSiblings(const fs::path& target) const
    {
        std::size_t count = 0;
        std::error_code ec;
        for (fs::directory_iterator it(root, ec), end; it != end && !ec; ++it) {
            if (it->path().filename().string().starts_with(target.filename().string() + ".tmp")) ++count;
        }
        return count;
    }

    fs::path root;
};

TEST_F(FileAtomicsTest, WritesThenReadsBackAndLeavesNoStage)
{
    const fs::path path = root / "record.json";
    std::string error;
    ASSERT_EQ(Os::writeFileAtomically(path, "hello world", error), Os::EFileWriteResult::Written) << error;
    EXPECT_TRUE(error.empty());
    EXPECT_EQ(countStageSiblings(path), 0u);

    std::string out;
    ASSERT_EQ(Os::readFile(path, out, error), Os::EFileReadResult::Read) << error;
    EXPECT_EQ(out, "hello world");
}

TEST_F(FileAtomicsTest, OverwritesExistingTargetWithNewBytes)
{
    const fs::path path = root / "record.json";
    std::string error;
    ASSERT_EQ(Os::writeFileAtomically(path, "first", error), Os::EFileWriteResult::Written) << error;
    ASSERT_EQ(Os::writeFileAtomically(path, "second-and-longer", error), Os::EFileWriteResult::Written) << error;
    std::string out;
    ASSERT_EQ(Os::readFile(path, out, error), Os::EFileReadResult::Read) << error;
    EXPECT_EQ(out, "second-and-longer");
    EXPECT_EQ(countStageSiblings(path), 0u);
}

TEST_F(FileAtomicsTest, MissingParentIsAnErrorAndWritesNothing)
{
    const fs::path path = root / "missing" / "record.json";
    std::string error;
    EXPECT_EQ(Os::writeFileAtomically(path, "x", error), Os::EFileWriteResult::Error);
    EXPECT_FALSE(error.empty());
    EXPECT_FALSE(fs::exists(path));
}

TEST_F(FileAtomicsTest, ReadReportsMissingAndRejectsNonRegularTargets)
{
    std::string out   = "keep";
    std::string error = "stale";
    EXPECT_EQ(Os::readFile(root / "nope.json", out, error), Os::EFileReadResult::Missing);
    EXPECT_EQ(out, "keep");
    EXPECT_TRUE(error.empty());

    const fs::path dir = root / "a-directory";
    fs::create_directories(dir);
    EXPECT_EQ(Os::readFile(dir, out, error), Os::EFileReadResult::Error);
    EXPECT_FALSE(error.empty());
    EXPECT_EQ(out, "keep");
}

} // namespace
} // namespace ya
