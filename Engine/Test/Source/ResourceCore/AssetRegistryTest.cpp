#include "Resource/Core/Meta/AssetRegistry.h"
#include "Resource/Core/Meta/AssetMeta.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <optional>
#include <string>

using ya::AssetId;
using ya::AssetMeta;
using ya::AssetRegistry;
using ya::EAssetDiagnosticCode;
using ya::normalizeAssetPathKey;

namespace
{
namespace fs = std::filesystem;

fs::path makeTempRoot()
{
    const fs::path dir = fs::temp_directory_path() / ("ya-asset-registry-" + AssetId::generate().toString());
    fs::create_directories(dir / "Content");
    return dir;
}

void writeText(const fs::path& path, const std::string& text)
{
    std::ofstream out(path, std::ios::binary);
    out << text;
}

AssetMeta makeMeta(const std::string& type)
{
    AssetMeta meta;
    meta.type = type;
    meta.uuid = AssetId::generate();
    return meta;
}

bool hasCode(const AssetRegistry& registry, EAssetDiagnosticCode code)
{
    for (const auto& diagnostic : registry.diagnostics()) {
        if (diagnostic.code == code) {
            return true;
        }
    }
    return false;
}
} // namespace

TEST(AssetRegistryTest, ScansSidecarsIntoBothTables)
{
    const fs::path root = makeTempRoot();
    const fs::path source = root / "Content" / "a.tex";
    writeText(source, "x");

    const AssetMeta meta = makeMeta("texture");
    meta.saveToFile(AssetMeta::metaPathFor(source.string()));

    AssetRegistry registry;
    ASSERT_TRUE(registry.scanRoots({root.string()}));

    EXPECT_EQ(registry.recordCount(), 1u);
    EXPECT_EQ(registry.diagnosticCount(), 0u);

    const auto* record = registry.findByUuid(meta.uuid);
    ASSERT_NE(record, nullptr);
    EXPECT_EQ(record->type, "texture");
    EXPECT_TRUE(record->hasSidecar);
    EXPECT_TRUE(record->hasSource);

    EXPECT_EQ(registry.uuidForPath(source.string()), std::optional<AssetId>(meta.uuid));
    EXPECT_EQ(registry.pathForUuid(meta.uuid), std::optional<std::string>(normalizeAssetPathKey(source.string())));
    ASSERT_NE(registry.findByPath(source.string()), nullptr);

    fs::remove_all(root);
}

TEST(AssetRegistryTest, DuplicateUuidIsReportedAndSecondIgnored)
{
    const fs::path root = makeTempRoot();
    const AssetMeta shared = makeMeta("texture");

    const fs::path first = root / "Content" / "first.tex";
    const fs::path second = root / "Content" / "second.tex";
    writeText(first, "x");
    writeText(second, "x");
    shared.saveToFile(AssetMeta::metaPathFor(first.string()));
    shared.saveToFile(AssetMeta::metaPathFor(second.string()));

    AssetRegistry registry;
    ASSERT_TRUE(registry.scanRoots({root.string()}));

    EXPECT_EQ(registry.recordCount(), 1u);
    EXPECT_TRUE(hasCode(registry, EAssetDiagnosticCode::DuplicateUuid));

    fs::remove_all(root);
}

TEST(AssetRegistryTest, SidecarWithoutSourceIsAWarningRecord)
{
    const fs::path root = makeTempRoot();
    const fs::path source = root / "Content" / "gone.tex";
    const AssetMeta meta = makeMeta("texture");
    meta.saveToFile(AssetMeta::metaPathFor(source.string())); // source file never created

    AssetRegistry registry;
    ASSERT_TRUE(registry.scanRoots({root.string()}));

    EXPECT_EQ(registry.recordCount(), 1u);
    const auto* record = registry.findByUuid(meta.uuid);
    ASSERT_NE(record, nullptr);
    EXPECT_FALSE(record->hasSource);
    EXPECT_TRUE(hasCode(registry, EAssetDiagnosticCode::SidecarWithoutSource));

    fs::remove_all(root);
}

TEST(AssetRegistryTest, InvalidSidecarAndMissingUuidAreDiagnostics)
{
    const fs::path root = makeTempRoot();

    const fs::path duplicateKey = root / "Content" / "dup.tex.ya-meta.json";
    writeText(duplicateKey, "{\"type\":\"texture\",\"type\":\"texture\"}");

    const fs::path noUuid = root / "Content" / "nouuid.tex.ya-meta.json";
    writeText(noUuid, "{\"type\":\"texture\",\"version\":1}");

    AssetRegistry registry;
    ASSERT_TRUE(registry.scanRoots({root.string()}));

    EXPECT_EQ(registry.recordCount(), 0u);
    EXPECT_TRUE(hasCode(registry, EAssetDiagnosticCode::InvalidSidecar));
    EXPECT_GE(registry.diagnosticCount(), 2u);

    fs::remove_all(root);
}
