#include "Core/System/VirtualFileSystem.h"
#include "Resource/Core/Meta/AssetRegistry.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <string>

namespace
{
namespace fs = std::filesystem;

fs::path makeManifestRoot()
{
    const fs::path root = fs::temp_directory_path() /
        ("ya-asset-manifest-" + ya::AssetId::generate().toString());
    fs::create_directories(root);
    return root;
}

void writeText(const fs::path& path, const std::string& text)
{
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    out << text;
}

std::string hex64(char fill)
{
    return std::string(64, fill);
}

std::string validManifest(const std::string& uuid, const std::string& file)
{
    return "{\"type\":\"package-assets\",\"version\":1,\"assets\":{\"" + uuid +
           "\":{\"kind\":\"Texture\",\"format\":\"source-v1\",\"file\":\"" + file +
           "\",\"path\":\"ProjectContent://Textures/a.png\"}}}";
}
} // namespace

TEST(AssetManifestTest, LoadsUuidAndCanonicalPathFromManifest)
{
    const fs::path root = makeManifestRoot();
    const std::string digest = hex64('a');
    const std::string relative = "Assets/aa/" + digest + ".png";
    writeText(root / relative, "bytes");
    const std::string uuid = "11111111-1111-4111-8111-111111111111";
    writeText(root / "Assets" / "manifest.json", validManifest(uuid, relative));

    ya::AssetRegistry registry;
    std::string error;
    ASSERT_TRUE(registry.loadFromManifest((root / "Assets" / "manifest.json").string(), root.string(), error))
        << error;
    EXPECT_TRUE(registry.isPackaged());
    ASSERT_EQ(registry.recordCount(), 1u);
    ya::AssetId id;
    std::string idError;
    ASSERT_TRUE(ya::AssetId::parse(uuid, id, idError)) << idError;
    const ya::AssetRecord* record = registry.findByUuid(id);
    ASSERT_NE(record, nullptr);
    EXPECT_EQ(record->type, "Texture");
    EXPECT_EQ(record->sourcePath, (root / relative).lexically_normal().string());
    EXPECT_EQ(registry.uuidForPath("ProjectContent://Textures/a.png"), std::optional<ya::AssetId>(id));
}

TEST(AssetManifestTest, RejectsUnknownFieldsDuplicatesAndBadHashPaths)
{
    const fs::path root = makeManifestRoot();
    const std::string uuid = "22222222-2222-4222-8222-222222222222";
    const std::string goodRelative = "Assets/bb/" + hex64('b') + ".png";
    const std::string good = validManifest(uuid, goodRelative);
    writeText(root / goodRelative, "bytes");

    auto expectRejected = [&](const std::string& text, const std::string& needle) {
        writeText(root / "Assets" / "manifest.json", text);
        ya::AssetRegistry registry;
        std::string error;
        EXPECT_FALSE(registry.loadFromManifest((root / "Assets" / "manifest.json").string(), root.string(), error));
        EXPECT_NE(error.find(needle), std::string::npos) << error;
    };

    expectRejected("{\"type\":\"package-assets\",\"version\":1,\"version\":1,\"assets\":{}}", "invalid");
    expectRejected("{\"type\":\"package-assets\",\"version\":1,\"assets\":{\"" + uuid +
                       "\":{\"kind\":\"Texture\",\"format\":\"source-v1\",\"file\":\"" + goodRelative +
                       "\",\"path\":\"ProjectContent://x.png\",\"extra\":1}}}", "unknown field");
    expectRejected(validManifest(uuid, "Assets/bb/not-a-sha.png"), "64-hex");
    expectRejected(validManifest(uuid, "Assets/cc/" + hex64('b') + ".png"), "does not match");
    expectRejected(validManifest(uuid, "../outside.png"), "escapes");
}

TEST(AssetManifestTest, PackagedVfsRefusesPathsOutsidePackageRoot)
{
    const fs::path root = makeManifestRoot();
    const fs::path package = root / "pkg";
    writeText(package / "Content" / "a.txt", "x");
    VirtualFileSystem vfs;
    vfs.mount(ya::kProjectContentMountName, package / "Content", 0);
    vfs.setPackageRoot(package);

    EXPECT_FALSE(vfs.translatePath("ProjectContent://a.txt").empty());
    EXPECT_TRUE(vfs.translatePath(std::string("/tmp/outside.txt")).empty());
    EXPECT_TRUE(vfs.translatePath(std::string("../outside.txt")).empty());
}

TEST(AssetManifestTest, ScanProjectInPackagedModeReadsOnlyTheManifest)
{
    const fs::path root = makeManifestRoot();
    const std::string digest = hex64('c');
    const std::string relative = "Assets/cc/" + digest + ".png";
    writeText(root / relative, "bytes");
    const std::string uuid = "55555555-5555-4555-8555-555555555555";
    writeText(root / "Assets" / "manifest.json", validManifest(uuid, relative));

    VirtualFileSystem vfs;
    vfs.setPackageRoot(root);
    ya::AssetRegistry registry;
    ASSERT_TRUE(registry.scanProject(vfs));
    EXPECT_EQ(registry.recordCount(), 1u);
    EXPECT_TRUE(registry.isPackaged());
}
