// The sidecar is an asset: it is read through the VFS namespace, not probed on the host
// first. This case makes the two answers disagree -- the working directory holds one
// sidecar and the VFS root holds another -- so whichever door the manager uses is visible.

#include "Resource/AssetManager.h"

#include "Core/System/VirtualFileSystem.h"
#include "Resource/Core/Meta/AssetMeta.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <string>

namespace ya
{
namespace
{

TEST(AssetSidecarDoorTest, TheSidecarIsReadThroughTheVirtualFileSystem)
{
    const auto originalCwd = std::filesystem::current_path();
    const auto root        = std::filesystem::temp_directory_path() /
                      ("ya-asset-sidecar-door-" + AssetId::generate().toString());
    const auto hostRoot = root / "host";
    const auto vfsRoot  = root / "vfs";
    std::filesystem::create_directories(hostRoot);
    std::filesystem::create_directories(vfsRoot);

    const std::string assetName = "door-asset.txt";
    const auto        sidecar   = std::filesystem::path(assetName + ".ya-meta.json");

    AssetMeta hostMeta;
    hostMeta.type = "model";
    hostMeta.uuid = AssetId::generate();
    hostMeta.saveToFile((hostRoot / sidecar).string());

    AssetMeta vfsMeta;
    vfsMeta.type = "texture";
    vfsMeta.uuid = AssetId::generate();
    vfsMeta.saveToFile((vfsRoot / sidecar).string());

    // The VFS is rooted where the real sidecar lives; the process then runs from a
    // different directory, which is exactly the state the old host probe preferred.
    std::filesystem::current_path(vfsRoot);
    VirtualFileSystem::init();
    std::filesystem::current_path(hostRoot);

    const AssetMeta& meta = AssetManager::get()->getOrLoadMeta(assetName);
    EXPECT_EQ(meta.type, "texture")
        << "the VFS answer has to win; a host probe would have read the 'model' sidecar";
    EXPECT_EQ(meta.uuid, vfsMeta.uuid);

    std::filesystem::current_path(originalCwd);
    std::filesystem::remove_all(root);
    // Leave a valid VFS for the suites that run after this one (the process has one
    // instance; this test replaced it, as the other VFS suites already do).
    VirtualFileSystem::init();
}

} // namespace
} // namespace ya
