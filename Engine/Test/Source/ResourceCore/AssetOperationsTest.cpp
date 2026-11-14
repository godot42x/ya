#include "Resource/Core/Tooling/AssetOperations.h"

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>

namespace ya
{

namespace
{

namespace fs = std::filesystem;

// JSON fragments spelled once: the fixtures below are literal documents, not a
// formatter exercise.
const std::string Q  = "\"";
const std::string NL = "\n";

// A content root under the system temp directory, with the cwd pinned to its
// parent so relative spellings resolve exactly as they do for a real project.
class ScopedRoot
{
  public:
    ScopedRoot()
    {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        // The root is named `Content` because that is what makes it a mount: a
        // declared `ProjectContent://...` spelling is resolved by the registry through the
        // last component of its roots, not through a project layout guess.
        _root = fs::temp_directory_path() / ("ya-asset-ops-" + std::to_string(stamp)) / "Content";
        fs::create_directories(_root);
        _previous = fs::current_path();
        fs::current_path(_root.parent_path());
    }

    ~ScopedRoot()
    {
        std::error_code ec;
        fs::current_path(_previous, ec);
        fs::remove_all(_root, ec);
    }

    ScopedRoot(const ScopedRoot&)            = delete;
    ScopedRoot& operator=(const ScopedRoot&) = delete;

    [[nodiscard]] std::string content() const { return _root.string(); }

  private:
    fs::path _root;
    fs::path _previous;
};

void writeText(const fs::path& path, const std::string& text)
{
    fs::create_directories(path.parent_path());
    std::ofstream file(path, std::ios::binary);
    file << text;
}

void writeSourceAsset(const fs::path& content, const std::string& relative, const std::string& uuid,
                      const std::string& type)
{
    const fs::path source = content / relative;
    writeText(source, "bytes");
    writeText(source.string() + ".ya-meta.json",
               "{" + NL + "  " + Q + "type" + Q + ": " + Q + type + Q + "," + NL + "  " + Q +
                   "version" + Q + ": 1," + NL + "  " + Q + "uuid" + Q + ": " + Q + uuid + Q +
                   "," + NL + "  " + Q + "settings" + Q + ": {}" + NL + "}" + NL);
}

constexpr const char* kTextureA = "11111111-1111-4111-8111-111111111111";
constexpr const char* kTextureB = "22222222-2222-4222-8222-222222222222";
constexpr const char* kTileset  = "33333333-3333-4333-8333-333333333333";
constexpr const char* kMesh     = "44444444-4444-4444-8444-444444444444";

std::string tilesetDocument(const std::string& atlasUuid, const std::string& hint)
{
    return "{" + NL + "  " + Q + "type" + Q + ": " + Q + "Tileset" + Q + "," + NL + "  " + Q +
           "version" + Q + ": 1," + NL + "  " + Q + "uuid" + Q + ": " + Q + kTileset + Q + "," + NL +
           "  " + Q + "atlas" + Q + ": {" + NL + "    " + Q + "uuid" + Q + ": " + Q + atlasUuid + Q +
           "," + NL + "    " + Q + "hint" + Q + ": " + Q + hint + Q + NL + "  }," + NL + "  " + Q +
           "tileWidth" + Q + ": 16," + NL + "  " + Q + "tileHeight" + Q + ": 16," + NL + "  " + Q +
           "columns" + Q + ": 1," + NL + "  " + Q + "solid" + Q + ": []" + NL + "}" + NL;
}

// Two references to one texture: a tileset (by uuid, a native document) and a lua
// script (by mount spelling). That is the acceptance case: mv must keep the uuid
// reference and report the spelling one instead of silently losing it.
void buildFixture(const std::string& content)
{
    const fs::path root(content);
    writeSourceAsset(root, "Textures/a.png", kTextureA, "Texture");
    writeSourceAsset(root, "Textures/b.png", kTextureB, "Texture");
    writeText(root / "Tilesets" / "town.yatileset.json",
              tilesetDocument(kTextureA, "ProjectContent://Textures/a.png"));
    writeText(root / "Scripts" / "Player.lua",
              "local atlas = " + Q + "ProjectContent://Textures/a.png" + Q + NL +
              "local built = " + Q + "ProjectContent://Textures/" + Q + " .. " + Q + "a.png" + Q + NL +
              "return atlas, built" + NL);
}

bool fileExists(const fs::path& path)
{
    std::error_code ec;
    return fs::exists(path, ec) && !ec;
}

std::size_t countCode(const std::vector<FAssetFinding>& findings, const std::string& code)
{
    std::size_t count = 0;
    for (const FAssetFinding& finding : findings) {
        if (finding.code == code) {
            ++count;
        }
    }
    return count;
}

AssetOperations makeOperations(const std::string& content)
{
    AssetOperations::FOptions options;
    options.contentRoot = content;
    return AssetOperations(std::move(options));
}

} // namespace

TEST(AssetOperationsTest, CheckReportsContractFindingsWithSeverity)
{
    ScopedRoot fixture;
    buildFixture(fixture.content());

    AssetOperations             operations = makeOperations(fixture.content());
    const FAssetCheckReport     report     = operations.check();
    ASSERT_TRUE(report.bScanned);
    EXPECT_EQ(report.assetCount, 3u);
    // The concatenated literal cannot be classified: a warning, not an error.
    EXPECT_EQ(countCode(report.findings, "UnclassifiedPayload"), 1u);
    EXPECT_EQ(report.errorCount(), 0u);

    // Kind mismatch is an error: the atlas field is typed for a texture.
    writeSourceAsset(fs::path(fixture.content()), "Meshes/box.glb", kMesh, "Mesh");
    writeText(fs::path(fixture.content()) / "Tilesets" / "town.yatileset.json",
              tilesetDocument(kMesh, "ProjectContent://Meshes/box.glb"));
    const FAssetCheckReport mismatched = operations.check();
    EXPECT_EQ(countCode(mismatched.findings, "KindMismatch"), 1u);
    EXPECT_EQ(mismatched.errorCount(), 1u);
}

TEST(AssetOperationsTest, WhereReportsForwardAndReverseEdges)
{
    ScopedRoot fixture;
    buildFixture(fixture.content());

    AssetOperations         operations = makeOperations(fixture.content());
    const FAssetWhereReport where      = operations.where(std::string("ProjectContent://Textures/a.png"));
    ASSERT_TRUE(where.bFound);
    EXPECT_EQ(where.subject.label, std::string(kTextureA));
    ASSERT_EQ(where.referencers.size(), 2u);
    EXPECT_EQ(where.referencers[0].nodeKey.rfind("asset:", 0), 0u);
    EXPECT_NE(where.referencers[1].nodeKey.find("Player.lua"), std::string::npos);

    const FAssetWhereReport tileset = operations.where(std::string(kTileset));
    ASSERT_TRUE(tileset.bFound);
    ASSERT_EQ(tileset.forward.size(), 1u);
    EXPECT_EQ(tileset.forward[0].label, std::string(kTextureA));
}

} // namespace ya
