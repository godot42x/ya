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
