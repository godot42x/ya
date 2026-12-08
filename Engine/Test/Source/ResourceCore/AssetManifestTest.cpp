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
    ASSERT_GE(registry.recordCount(), 1u);
    ya::AssetId id;
    std::string idError;
    ASSERT_TRUE(ya::AssetId::parse(uuid, id, idError)) << idError;
    const ya::AssetRecord* record = registry.findByUuid(id);
    ASSERT_NE(record, nullptr);
    EXPECT_EQ(record->type, "Texture");
    // The registry canonicalizes the path it records, so the expectation has to as well:
    // on macOS the temp root is `/var/...`, a symlink into `/private/var/...`, and comparing
    // the two spellings made this test fail on a machine where nothing was wrong.
    EXPECT_EQ(record->sourcePath, fs::weakly_canonical(root / relative).string());
    EXPECT_EQ(registry.uuidForPath("ProjectContent://Textures/a.png"), std::optional<ya::AssetId>(id));
}

TEST(AssetManifestTest, LoadsMultipleSubassetsSharingOnePhysicalGlb)
{
    const fs::path root = makeManifestRoot();
    const std::string relative = "Assets/dd/" + hex64('d') + ".glb";
    writeText(root / relative, "glb bytes");
    std::string manifest = R"JSON({"type":"package-assets","version":1,"assets":{
"11111111-1111-4111-8111-111111111111":{"kind":"Mesh","format":"glb-v1","file":"@REL@","path":"ProjectContent://Models/hero.glb#Mesh/Body","entry":0},
"22222222-2222-4222-8222-222222222222":{"kind":"Skin","format":"glb-v1","file":"@REL@","path":"ProjectContent://Models/hero.glb#Skin/Rig","entry":1},
"33333333-3333-4333-8333-333333333333":{"kind":"Animation","format":"glb-v1","file":"@REL@","path":"ProjectContent://Models/hero.glb#Animation/Wave","entry":2}
}})JSON";
    for (std::size_t pos = manifest.find("@REL@"); pos != std::string::npos; pos = manifest.find("@REL@", pos)) {
        manifest.replace(pos, 5, relative);
    }
    writeText(root / "Assets" / "manifest.json", manifest);

    ya::AssetRegistry registry;
    std::string error;
    ASSERT_TRUE(registry.loadFromManifest((root / "Assets" / "manifest.json").string(), root.string(), error))
        << error;
    ASSERT_GE(registry.recordCount(), 3u);

    const auto check = [&](const char* uuidText, const char* kind, uint32_t entry) {
        ya::AssetId id;
        std::string idError;
        ASSERT_TRUE(ya::AssetId::parse(uuidText, id, idError)) << idError;
        const ya::AssetRecord* record = registry.findByUuid(id);
        ASSERT_NE(record, nullptr);
        EXPECT_EQ(record->type, kind);
        EXPECT_EQ(record->packagedFormat, "glb-v1");
        EXPECT_EQ(record->packagedEntry, entry);
        EXPECT_EQ(record->sourcePath, fs::weakly_canonical(root / relative).string());
    };
    check("11111111-1111-4111-8111-111111111111", "Mesh", 0);
    check("22222222-2222-4222-8222-222222222222", "Skin", 1);
    check("33333333-3333-4333-8333-333333333333", "Animation", 2);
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
    EXPECT_GE(registry.recordCount(), 1u);
    EXPECT_TRUE(registry.isPackaged());
}
