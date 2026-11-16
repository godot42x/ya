#include "Core/Common/Sha256.h"
#include "Core/Os/File.h"
#include "Resource/Core/Meta/AssetImport.h"
#include "Resource/Core/Meta/DerivedCache.h"

#include <gtest/gtest.h>

#include <cstdlib>
#include <filesystem>
#include <map>
#include <memory>
#include <string>

namespace
{
namespace fs = std::filesystem;

struct DerivedTempDir
{
    fs::path path;
    DerivedTempDir()
    {
        path = fs::temp_directory_path() / ("ya-derived-test-" + ya::sha256::digest(std::to_string(std::rand())));
        fs::create_directories(path);
    }
    ~DerivedTempDir()
    {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

ya::FDerivedInput derivedInput(const std::string& path, const std::string& bytes)
{
    return {path, ya::sha256::prefixed(ya::sha256::digest(bytes))};
}

std::string keyFor(const ya::AssetMeta& meta, uint32_t version = 1)
{
    return ya::DerivedCache::computeBuildKey("Texture", version, meta, {derivedInput("ProjectContent://a.png", "bytes")},
                                             nlohmann::json::object());
}

class FakeImporter final : public ya::IAssetImporter
{
  public:
    std::string_view typeName() const override { return "Fake"; }
    uint32_t version() const override { return 1; }
    bool import(ya::FAssetImportContext& context, std::string& error) const override
    {
        if (!context.addInput(context.asset.sourcePath, context.sourceSpelling, error)) return false;
        return context.addProduct(context.asset.uuid,
                                  ya::FDerivedProduct{"", "Texture", "image-v1", "@source", 0}, error);
    }
};

struct FakeRegistrar
{
    FakeRegistrar() { ya::AssetImporterRegistry::get().registerImporter(std::make_unique<FakeImporter>()); }
};
FakeRegistrar g_fakeRegistrar;
} // namespace

TEST(DerivedCacheTest, BuildKeyIsSensitiveToEveryContractInput)
{
    ya::AssetMeta meta;
    meta.settings = {{"colorSpace", "srgb"}};
    const std::string base = keyFor(meta);
    EXPECT_EQ(ya::DerivedCache::generationFor(base).size(), 16u);
    EXPECT_NE(base, keyFor(meta, 2));

    ya::AssetMeta changedSettings = meta;
    changedSettings.settings = {{"colorSpace", "linear"}};
    EXPECT_NE(base, keyFor(changedSettings));

    ya::AssetMeta changedInput = meta;
    changedInput.subassets.push_back({.id = "shadow", .name = "Shadow", .type = "Texture", .path = "shadow.png"});
    EXPECT_NE(base, keyFor(changedInput));

    const std::string otherInput = ya::DerivedCache::computeBuildKey(
        "Texture", 1, meta, {derivedInput("ProjectContent://a.png", "different")}, nlohmann::json::object());
    EXPECT_NE(base, otherInput);
}

TEST(DerivedCacheTest, PublishLoadsAndPrunesOlderGenerations)
{
    DerivedTempDir directory;
    ya::DerivedCache cache(directory.path);
    ya::AssetId id;
    std::string error;
    ASSERT_TRUE(ya::AssetId::parse("09b7ba4e-3cd1-4c24-a22f-43ff3bf4e1ff", id, error));

    ya::AssetMeta meta;
    meta.settings = {{"colorSpace", "srgb"}};
    auto publish = [&](const std::string& key) {
        const fs::path staging = cache.createStaging(id, error);
        EXPECT_FALSE(staging.empty()) << error;
        std::map<std::string, ya::FDerivedProduct> products;
        products[id.toString()] = ya::FDerivedProduct{"", "Texture", "image-v1", "@source", 0};
        EXPECT_TRUE(cache.publish(id, key, {derivedInput("ProjectContent://a.png", "bytes")}, products, staging, error))
            << error;
    };

    const std::string first = keyFor(meta);
    publish(first);
    ya::FDerivedCurrent current;
    ya::FDerivedManifest manifest;
    ASSERT_TRUE(cache.loadManifest(id, current, manifest, error)) << error;
    EXPECT_EQ(current.buildKey, first);
    ASSERT_EQ(manifest.products.count(id.toString()), 1u);

    const std::string second = keyFor(meta, 2);
    publish(second);
    ASSERT_TRUE(cache.loadCurrent(id, current, error));
    EXPECT_EQ(current.buildKey, second);
    EXPECT_TRUE(fs::is_directory(directory.path / id.toString() / ya::DerivedCache::generationFor(first)));

    const std::string third = keyFor(meta, 3);
    publish(third);
    EXPECT_FALSE(fs::is_directory(directory.path / id.toString() / ya::DerivedCache::generationFor(first)));
    EXPECT_TRUE(fs::is_directory(directory.path / id.toString() / ya::DerivedCache::generationFor(second)));

    EXPECT_FALSE(cache.publish(id, "not-a-key", {}, {}, directory.path / "missing", error));
    ASSERT_TRUE(cache.loadCurrent(id, current, error));
    EXPECT_EQ(current.buildKey, third);
}

TEST(AssetImportServiceTest, ImportsThenReusesAndForces)
{
    DerivedTempDir directory;
    ya::DerivedCache cache(directory.path / "Derived");
    const fs::path source = directory.path / "fake.tex";
    std::string error;
    ASSERT_EQ(ya::Os::writeFileAtomically(source, "payload", error), ya::Os::EFileWriteResult::Written);

    ya::AssetRecord record;
    ASSERT_TRUE(ya::AssetId::parse("20554958-9766-404e-98a0-d108a49b5ddc", record.uuid, error));
    record.type        = "Fake";
    record.sourcePath  = source.string();
    record.hasSource   = true;
    record.meta.type   = "Fake";
    record.meta.uuid   = record.uuid;
    record.meta.version = 1;

    const ya::FAssetImportResult first = ya::AssetImportService::importAsset(record, "ProjectContent://fake.tex", cache, false);
    EXPECT_TRUE(first.bImported) << first.error;
    const ya::FAssetImportResult second = ya::AssetImportService::importAsset(record, "ProjectContent://fake.tex", cache, false);
    EXPECT_TRUE(second.bUpToDate) << second.error;
    const ya::FAssetImportResult forced = ya::AssetImportService::importAsset(record, "ProjectContent://fake.tex", cache, true);
    EXPECT_TRUE(forced.bImported) << forced.error;
}
