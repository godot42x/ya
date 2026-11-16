#include "Core/System/VirtualFileSystem.h"
#include "Resource/AssetManager.h"
#include "Resource/Core/Meta/AssetMeta.h"
#include "Resource/Core/Meta/AssetRegistry.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>

namespace ya
{
namespace
{

class AssetPathNormalizationTest : public ::testing::Test
{
  protected:
    std::filesystem::path _originalCwd;
    std::filesystem::path _tempRoot;
    std::filesystem::path _gameRoot;

    void SetUp() override
    {
        _originalCwd = std::filesystem::current_path();
        _tempRoot    = std::filesystem::temp_directory_path() /
                    std::filesystem::path("ya-asset-path-normalization-test-" +
                                          std::to_string(::testing::UnitTest::GetInstance()->random_seed()) + "-" +
                                          std::to_string(::testing::UnitTest::GetInstance()->current_test_info()->line()));
        _gameRoot    = _tempRoot / "Example" / "PathGame";

        std::filesystem::remove_all(_tempRoot);
        std::filesystem::create_directories(_tempRoot / "Engine" / "Content" / "Textures");
        std::filesystem::create_directories(_tempRoot / "Engine" / "ThirdParty" / "Assets");
        std::filesystem::create_directories(_gameRoot / "Content" / "Textures");
        std::filesystem::current_path(_tempRoot);

        VirtualFileSystem::init();
        auto* vfs = VirtualFileSystem::get();
        ASSERT_NE(vfs, nullptr);
        // The same three mounts a project gets at bootstrap; the third-party tree is a
        // plain extra mount here so the test can prove the table picks the deepest root.
        mountProjectMounts(*vfs, _gameRoot, _gameRoot / "Content", _tempRoot / "Engine");
        vfs->mount("ThirdParty", _tempRoot / "Engine" / "ThirdParty");
    }

    void TearDown() override
    {
        std::filesystem::current_path(_originalCwd);
        std::filesystem::remove_all(_tempRoot);
    }
};

TEST_F(AssetPathNormalizationTest, NormalizeAssetPathReturnsTheCanonicalSpelling)
{
    // Mount roots are canonicalized by the VFS (symlinked temp dirs resolve to their
    // physical form), so absolute inputs must be canonicalized too.
    const auto engineContentAbs = std::filesystem::weakly_canonical(_tempRoot / "Engine" / "Content" / "Textures" / "sky.hdr");
    const auto gameContentAbs   = std::filesystem::weakly_canonical(_gameRoot / "Content" / "Textures" / "albedo.png");
    const auto thirdPartyAbs    = std::filesystem::weakly_canonical(_tempRoot / "Engine" / "ThirdParty" / "Assets" / "mesh.obj");

    // A disk path reads back as the spelling of the deepest mount that contains it.
    EXPECT_EQ(AssetManager::normalizeAssetPath(engineContentAbs.generic_string()), "Engine://Content/Textures/sky.hdr");
    EXPECT_EQ(AssetManager::normalizeAssetPath(gameContentAbs.generic_string()), "ProjectContent://Textures/albedo.png");
    EXPECT_EQ(AssetManager::normalizeAssetPath(thirdPartyAbs.generic_string()), "ThirdParty://Assets/mesh.obj");

    // A spelling is idempotent: the canonical form is the one this table answers.
    EXPECT_EQ(AssetManager::normalizeAssetPath("Engine://Content/Textures/sky.hdr"), "Engine://Content/Textures/sky.hdr");

    // A shallower spelling of the same file folds onto the deeper root, so one file has
    // exactly one spelling in the index.
    EXPECT_EQ(AssetManager::normalizeAssetPath("Project://Content/Textures/albedo.png"), "ProjectContent://Textures/albedo.png");

    // A relative path is not a declaration and is not rewritten: only `Mount://rel`
    // names a file through the mount table.
    EXPECT_EQ(AssetManager::normalizeAssetPath("Content/Textures/albedo.png"), "Content/Textures/albedo.png");
}

TEST_F(AssetPathNormalizationTest, VfsSeparatesLogicalPathsFromIoTranslation)
{
    auto* vfs = VirtualFileSystem::get();
    ASSERT_NE(vfs, nullptr);

    const auto engineContentAbs = std::filesystem::weakly_canonical(_tempRoot / "Engine" / "Content" / "Textures" / "sky.hdr");
    const auto gameContentAbs   = std::filesystem::weakly_canonical(_gameRoot / "Content" / "Textures" / "albedo.png");
    const auto thirdPartyAbs    = std::filesystem::weakly_canonical(_tempRoot / "Engine" / "ThirdParty" / "Assets" / "mesh.obj");

    EXPECT_EQ(vfs->toVfsPath(engineContentAbs.generic_string()), "Engine://Content/Textures/sky.hdr");
    EXPECT_EQ(vfs->toVfsPath(gameContentAbs.generic_string()), "ProjectContent://Textures/albedo.png");
    EXPECT_EQ(vfs->toVfsPath(thirdPartyAbs.generic_string()), "ThirdParty://Assets/mesh.obj");

    EXPECT_EQ(vfs->translatePath("Engine://Content/Textures/sky.hdr").lexically_normal(), engineContentAbs);
    EXPECT_EQ(vfs->translatePath("ProjectContent://Textures/albedo.png").lexically_normal(), gameContentAbs);
    EXPECT_EQ(vfs->translatePath("ThirdParty://Assets/mesh.obj").lexically_normal(), thirdPartyAbs);
}

TEST_F(AssetPathNormalizationTest, SubassetPathUsesMountSpellingAndLabelSuffix)
{
    const auto source = _gameRoot / "Content" / "Textures" / "atlas.glb";
    std::ofstream(source) << "glTF";
    AssetMeta meta;
    meta.uuid = AssetId::generate();
    meta.type = "Model";
    const AssetId child = AssetId::generate();
    meta.subassets["Mesh/Body"] = child;
    meta.saveToFile(AssetMeta::metaPathFor(source.generic_string()));

    AssetRegistry registry;
    registry.setMountTable(VirtualFileSystem::get());
    ASSERT_TRUE(registry.scanRoots({(_gameRoot / "Content").generic_string()}));
    ASSERT_EQ(registry.diagnosticCount(), 0u);
    const auto path = registry.pathForUuid(child);
    ASSERT_TRUE(path.has_value());
    EXPECT_EQ(*path, "ProjectContent://Textures/atlas.glb#Mesh/Body");
}

} // namespace
} // namespace ya
