#include "Resource/Core/Tooling/AssetOperations.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <string>

namespace ya
{
namespace
{

namespace fs = std::filesystem;

// The test runs inside the checkout. Pin the repo root to a file every real
// binary asset in this test sits beside, so the case does not depend on the
// harness picking a working directory: walk up from this source file, then
// from the process cwd, until "Engine/Content" is found.
fs::path probeRepoRoot(fs::path dir)
{
    std::error_code ec;
    for (; !dir.empty(); dir = dir.parent_path()) {
        if (fs::is_regular_file(dir / "Engine" / "Content" / "Assets" / "backpack" / "backpack.obj", ec)) {
            return dir;
        }
        if (dir == dir.root_path()) {
            break;
        }
    }
    return {};
}

fs::path findRepoRoot()
{
    std::error_code ec;
    if (const fs::path fromSource = probeRepoRoot(fs::absolute(fs::path(__FILE__), ec).parent_path());
        !fromSource.empty()) {
        return fromSource;
    }
    return probeRepoRoot(fs::current_path(ec));
}

AssetOperations::FOptions optionsAt(const fs::path& root)
{
    AssetOperations::FOptions options;
    options.contentRoot = (root / "Engine" / "Content").string();
    options.engineRoot  = (root / "Engine").string();
    return options;
}

} // namespace

// Ledge line 547: `ya asset inspect` must explain a binary/import asset from its
// bytes and sidecar -- type, size, import settings, sub-resources -- without an
// importer or a DCC. Two real assets of different types prove the answer is not
// hardwired to one kind: a model import source (with sub-resources and an import
// field) and a texture (a plain file whose type is all the registry needs).
TEST(AssetInspectTest, ExplainsRealModelAndTextureFromBytes)
{
    const fs::path root = findRepoRoot();
    ASSERT_FALSE(root.empty()) << "could not locate the checkout from Engine/Content/Assets/backpack/backpack.obj";
    AssetOperations operations(optionsAt(root));

    // A model import source: registered type, sidecar type, sub-resources, and
    // the import field that drove its Derived generation.
    const std::string modelPath = (root / "Engine" / "Content" / "Assets" / "backpack" / "backpack.obj").string();
    const FAssetInspectReport model = operations.inspectAsset(modelPath);
    ASSERT_TRUE(model.bFound) << modelPath;
    EXPECT_GT(model.sizeBytes, 0u);
    EXPECT_EQ(model.typeName, "ModelSource");
    EXPECT_EQ(model.sidecarType, "model");
    EXPECT_FALSE(model.subassets.empty());
    ASSERT_TRUE(model.settings.is_object());
    ASSERT_TRUE(model.settings.contains("materialFamily")) << model.settings.dump();
    EXPECT_EQ(model.settings["materialFamily"].get<std::string>(), "pbr");

    // A texture: a different real asset type; the registry alone names it and
    // the file size comes from disk (nothing is decoded).
    const std::string texturePath = (root / "Engine" / "Content" / "Assets" / "backpack" / "normal.png").string();
    const FAssetInspectReport texture = operations.inspectAsset(texturePath);
    ASSERT_TRUE(texture.bFound) << texturePath;
    EXPECT_GT(texture.sizeBytes, 0u);
    EXPECT_EQ(texture.typeName, "Texture");
    EXPECT_TRUE(texture.subassets.empty());
}

// A path that names no file is a named error, not empty output.
TEST(AssetInspectTest, MissingPathIsANamedError)
{
    const fs::path root = findRepoRoot();
    ASSERT_FALSE(root.empty());
    AssetOperations operations(optionsAt(root));

    const std::string missing =
        (root / "Engine" / "Content" / "Assets" / "backpack" / "does_not_exist.glb").string();
    const FAssetInspectReport report = operations.inspectAsset(missing);
    EXPECT_FALSE(report.bFound);
    ASSERT_FALSE(report.findings.empty());
    EXPECT_EQ(report.findings.front().code, "AssetNotFound");
    EXPECT_NE(report.findings.front().message.find("does_not_exist.glb"), std::string::npos);
}

} // namespace ya
