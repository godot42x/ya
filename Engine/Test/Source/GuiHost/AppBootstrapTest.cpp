#include "GUI/Host/AppBootstrap.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>

namespace
{
namespace fs = std::filesystem;

struct BootstrapTempRoot
{
    fs::path path;
    BootstrapTempRoot()
    {
        path = fs::temp_directory_path() / "ya-bootstrap-test-root";
        std::error_code ec;
        fs::remove_all(path, ec);
        fs::create_directories(path, ec);
    }
    ~BootstrapTempRoot()
    {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};
} // namespace

TEST(AppBootstrapTest, ManifestIsTheOnlyPackagedSignal)
{
    BootstrapTempRoot root;
    EXPECT_FALSE(ya::AppBootstrap::isPackagedRuntimeRoot(root.path));

    fs::create_directories(root.path / "Engine");
    EXPECT_FALSE(ya::AppBootstrap::isPackagedRuntimeRoot(root.path));

    fs::create_directories(root.path / "Assets");
    fs::create_directories(root.path / "Assets" / "manifest.json");
    EXPECT_FALSE(ya::AppBootstrap::isPackagedRuntimeRoot(root.path));

    fs::remove_all(root.path / "Assets" / "manifest.json");
    std::ofstream(root.path / "Assets" / "manifest.json") << "{}";
    EXPECT_TRUE(ya::AppBootstrap::isPackagedRuntimeRoot(root.path));
}

TEST(AppBootstrapTest, EngineTreeNeedsContentNotJustTheDirectory)
{
    BootstrapTempRoot root;
    const fs::path    engine = root.path / "Engine";

    // Absent is not a tree.
    EXPECT_FALSE(ya::AppBootstrap::isEngineTree(engine));

    // A bare Engine/ directory is not a tree either. This is the shape a failed
    // launch leaves behind, so accepting it would make the mistake permanent.
    fs::create_directories(engine);
    EXPECT_FALSE(ya::AppBootstrap::isEngineTree(engine));

    // Saved/Logs is the exact leftover the logger creates on a mis-mount. It must
    // never be enough on its own -- that was the bug: the mount was pinned to a
    // stub with only Saved in it, and every Engine:// path failed from then on.
    fs::create_directories(engine / "Saved" / "Logs");
    EXPECT_FALSE(ya::AppBootstrap::isEngineTree(engine));

    // Content alone is still not enough: ThirdParty is mounted right after Engine,
    // so a root without it cannot serve the mount table either.
    fs::create_directories(engine / "Content");
    EXPECT_FALSE(ya::AppBootstrap::isEngineTree(engine));

    fs::create_directories(engine / "ThirdParty");
    EXPECT_TRUE(ya::AppBootstrap::isEngineTree(engine));

    // Empty path never counts.
    EXPECT_FALSE(ya::AppBootstrap::isEngineTree({}));
}

TEST(AppBootstrapTest, EngineTreeRejectsAPathThatIsAFile)
{
    BootstrapTempRoot root;
    const fs::path    engine = root.path / "Engine";
    std::ofstream(engine) << "not a directory";

    ASSERT_TRUE(fs::is_regular_file(engine));
    EXPECT_FALSE(ya::AppBootstrap::isEngineTree(engine));
}

