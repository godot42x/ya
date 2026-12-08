#include "Resource/Core/Tooling/AssetOperations.h"

#include "Core/Os/InstanceRegistry.h"
#include "Resource/Core/Meta/AssetMeta.h"
#include "Core/Os/OsProcessLock.h"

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
        _project = _root.parent_path();
        fs::create_directories(_root);
        _previous = fs::current_path();
        fs::current_path(_root.parent_path());
    }

    ~ScopedRoot()
    {
        std::error_code ec;
        fs::current_path(_previous, ec);
        fs::remove_all(_project, ec);
    }

    ScopedRoot(const ScopedRoot&)            = delete;
    ScopedRoot& operator=(const ScopedRoot&) = delete;

    [[nodiscard]] std::string content() const { return _root.string(); }

  private:
    fs::path _root;
    fs::path _project;
    fs::path _previous;
};

void writeText(const fs::path& path, const std::string& text)
{
    fs::create_directories(path.parent_path());
    std::ofstream file(path, std::ios::binary);
    file << text;
}

fs::path extendedPath(const fs::path& path)
{
    const std::string  name = path.filename().string();
    return fs::path(L"\\\\?\\" + fs::absolute(path.parent_path()).wstring() + L"\\" +
                    std::wstring(name.begin(), name.end()));
}

void writeUncreatableName(const fs::path& path, const std::string& text)
{
    fs::create_directories(path.parent_path());
#ifdef _WIN32
    std::ofstream file(extendedPath(path), std::ios::binary);
#else
    std::ofstream file(path, std::ios::binary);
#endif
    file << text;
}

void removeUncreatableName(const fs::path& path)
{
    std::error_code ec;
#ifdef _WIN32
    fs::remove(extendedPath(path), ec);
#else
    fs::remove(path, ec);
#endif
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
    // 3 authored assets + the 6 engine builtin meshes that P4 registers.
    EXPECT_EQ(report.assetCount, 9u);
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

TEST(AssetOperationsTest, CheckReportsWindowsInvalidAssetPath)
{
    ScopedRoot fixture;
    buildFixture(fixture.content());
    const fs::path badSource = fs::path(fixture.content()) / "Textures" / "bad.";
    writeUncreatableName(badSource, "x");

    const FAssetCheckReport report = makeOperations(fixture.content()).check();
    ASSERT_TRUE(report.bScanned);
    EXPECT_EQ(countCode(report.findings, "InvalidAssetPath"), 1u);
    EXPECT_EQ(report.errorCount(), 1u);
    removeUncreatableName(badSource);
}

TEST(AssetOperationsTest, MoveRejectsWindowsInvalidTarget)
{
    ScopedRoot fixture;
    buildFixture(fixture.content());
    AssetOperations operations = makeOperations(fixture.content());

    const FAssetWriteReport report =
        operations.move("ProjectContent://Textures/a.png", "ProjectContent://Textures/bad:name.png", false);
    EXPECT_EQ(countCode(report.findings, "MalformedSpelling"), 1u);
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

AssetOperations makeProjectOperations(const std::string& content, const std::string& projectFile)
{
    AssetOperations::FOptions options;
    options.contentRoot = content;
    options.projectRoot = fs::path(content).parent_path().string();
    options.projectFile = projectFile;
    return AssetOperations(std::move(options));
}

TEST(AssetOperationsTest, ImportSettingsWritesColorSpaceAndKeepsSidecarSparse)
{
    ScopedRoot fixture;
    buildFixture(fixture.content());
    AssetOperations operations = makeOperations(fixture.content());

    const FAssetSettingsReport before = operations.importSettings("ProjectContent://Textures/a.png");
    EXPECT_FALSE(before.bExternal);
    EXPECT_EQ(before.importer, "Texture");
    EXPECT_TRUE(before.settings.empty());

    const FAssetSettingsReport written =
        operations.updateImportSettings("ProjectContent://Textures/a.png", {{"colorSpace", "linear"}});
    ASSERT_TRUE(written.bChanged) << (written.findings.empty() ? "no finding" : written.findings.front().message);
    EXPECT_EQ(written.settings["colorSpace"], "linear");

    const AssetMeta saved = AssetMeta::loadFromFile(
        (fs::path(fixture.content()) / "Textures/a.png.ya-meta.json").string());
    ASSERT_EQ(saved.settings.size(), 1u);
    EXPECT_EQ(saved.settings["colorSpace"], "linear");
    EXPECT_EQ(saved.uuid.toString(), kTextureA);

    const FAssetSettingsReport unchanged =
        operations.updateImportSettings("ProjectContent://Textures/a.png", {{"colorSpace", "linear"}});
    EXPECT_FALSE(unchanged.bChanged);
}

namespace
{
fs::path externalEngineRoot(const ScopedRoot& fixture);
AssetOperations makeExternalOperations(const ScopedRoot& fixture, const fs::path& engineRoot);
void writeExternalMeta(const fs::path& projectRoot, const std::string& mountRelative, const AssetMeta& meta);
} // namespace

TEST(AssetOperationsTest, ImportSettingsRejectsUnknownEnumValue)
{
    ScopedRoot fixture;
    buildFixture(fixture.content());
    AssetOperations operations = makeOperations(fixture.content());

    const FAssetSettingsReport rejected =
        operations.updateImportSettings("ProjectContent://Textures/a.png", {{"colorSpace", "sRGB"}});
    EXPECT_FALSE(rejected.bChanged);
    EXPECT_EQ(countCode(rejected.findings, "InvalidImportSettings"), 1u);

    const AssetMeta saved = AssetMeta::loadFromFile(
        (fs::path(fixture.content()) / "Textures/a.png.ya-meta.json").string());
    EXPECT_TRUE(saved.settings.empty());
    EXPECT_EQ(countCode(operations.check().findings, "InvalidSidecar"), 0u);
}

TEST(AssetOperationsTest, ImportSettingsWritesExternalOverride)
{
    ScopedRoot fixture;
    const fs::path engineRoot = externalEngineRoot(fixture);
    const fs::path source = engineRoot / "Content" / "Textures" / "shared.png";
    writeText(source, "png");

    AssetMeta upstream;
    upstream.type = "texture";
    upstream.uuid = AssetId::generate();
    upstream.settings["colorSpace"] = "srgb";
    upstream.saveToFile(AssetMeta::metaPathFor(source.string()));

    AssetMeta overrideMeta;
    overrideMeta.type = "texture";
    overrideMeta.uuid = upstream.uuid;
    overrideMeta.bOverride = true;
    overrideMeta.basedOn = AssetMeta::stableHash(upstream);
    const fs::path projectRoot = fs::path(fixture.content()).parent_path();
    writeExternalMeta(projectRoot, "Engine/Content/Textures/shared.png", overrideMeta);

    AssetOperations operations = makeExternalOperations(fixture, engineRoot);
    const FAssetSettingsReport before = operations.importSettings("Engine://Content/Textures/shared.png");
    ASSERT_TRUE(before.bExternal)
        << (before.findings.empty() ? "no finding" : before.findings.front().code + ": " + before.findings.front().message);
    ASSERT_FALSE(before.sidecarPath.empty());

    const FAssetSettingsReport written =
        operations.updateImportSettings("Engine://Content/Textures/shared.png", {{"colorSpace", "linear"}});
    ASSERT_TRUE(written.bChanged) << (written.findings.empty() ? "no finding" : written.findings.front().message);
    EXPECT_EQ(written.settings["colorSpace"], "linear");

    const AssetMeta saved = AssetMeta::loadFromFile(before.sidecarPath);
    ASSERT_TRUE(saved.bOverride);
    EXPECT_EQ(saved.overrides["colorSpace"], "linear");
    EXPECT_EQ(saved.settings.size(), 0u) << "override sidecar must stay sparse";
    EXPECT_EQ(saved.basedOn, AssetMeta::stableHash(AssetMeta::loadFromFile(AssetMeta::metaPathFor(source.string()))));

}

TEST(AssetOperationsTest, ImportSettingsRejectsUnknownFields)
{
    ScopedRoot fixture;
    buildFixture(fixture.content());
    AssetOperations operations = makeOperations(fixture.content());

    const FAssetSettingsReport rejected =
        operations.updateImportSettings("ProjectContent://Textures/a.png", {{"notARealSetting", true}});
    EXPECT_FALSE(rejected.bChanged);

    const AssetMeta saved = AssetMeta::loadFromFile(
        (fs::path(fixture.content()) / "Textures/a.png.ya-meta.json").string());
    EXPECT_TRUE(saved.settings.empty());
    ASSERT_FALSE(rejected.findings.empty());
    EXPECT_EQ(rejected.findings.front().code, "InvalidImportSettings");
}

TEST(AssetOperationsTest, MoveDryRunListsUuidAndPathReferencersWithoutTouchingDisk)
{
    ScopedRoot fixture;
    buildFixture(fixture.content());
    AssetOperations operations = makeOperations(fixture.content());

    const FAssetWriteReport report = operations.move(
        "ProjectContent://Textures/a.png", "ProjectContent://Textures/Moved/a.png", false);

    for (const FAssetFinding& finding : report.findings) {
        EXPECT_NE(finding.severity, EAssetFindingSeverity::Error) << finding.message;
    }
    EXPECT_TRUE(report.bDryRun);
    EXPECT_FALSE(report.bApplied);
    EXPECT_EQ(report.referencers.size(), 2u);
    EXPECT_TRUE(report.pathReferencers.empty()); // dry-run cannot tell path from uuid refs without rescanning
    EXPECT_FALSE(fileExists(fs::path(fixture.content()) / "Textures/Moved/a.png"));
    EXPECT_TRUE(fileExists(fs::path(fixture.content()) / "Textures/a.png"));
}

TEST(AssetOperationsTest, MoveApplyKeepsUuidAndReportsPathReference)
{
    ScopedRoot fixture;
    buildFixture(fixture.content());
    AssetOperations operations = makeOperations(fixture.content());

    const FAssetWriteReport report = operations.move(
        "ProjectContent://Textures/a.png", "ProjectContent://Textures/Moved/a.png", true);

    ASSERT_TRUE(report.bApplied) << (report.findings.empty() ? "no finding" : report.findings.front().message);
    EXPECT_TRUE(fileExists(fs::path(fixture.content()) / "Textures/Moved/a.png"));
    EXPECT_TRUE(fileExists(fs::path(fixture.content()) / "Textures/Moved/a.png.ya-meta.json"));
    EXPECT_FALSE(fileExists(fs::path(fixture.content()) / "Textures/a.png"));
    EXPECT_EQ(countCode(report.findings, "PathReferenceBroken"), 1u);

    const FAssetCheckReport after = operations.check();
    // Moving a texture leaves the Lua path literal naming a .png with no identity:
    // that is now an explicit UnresolvedReference error, not a silently broken path.
    EXPECT_EQ(after.errorCount(), 1u);
    EXPECT_EQ(countCode(after.findings, "UnresolvedReference"), 1u);

    const FAssetWhereReport moved = operations.where("ProjectContent://Textures/Moved/a.png");
    ASSERT_TRUE(moved.bFound);
    EXPECT_EQ(moved.subject.label, std::string(kTextureA));
    ASSERT_EQ(moved.referencers.size(), 1u); // the UUID tileset; the Lua path literal is broken
    EXPECT_EQ(moved.referencers[0].label, std::string(kTileset));
}

TEST(AssetOperationsTest, MoveRejectsWrongExtensionAndExistingTarget)
{
    ScopedRoot fixture;
    buildFixture(fixture.content());
    AssetOperations operations = makeOperations(fixture.content());

    const FAssetWriteReport wrong = operations.move(
        "ProjectContent://Textures/a.png", "ProjectContent://Textures/a.wav", true);
    EXPECT_EQ(countCode(wrong.findings, "InvalidTargetExtension"), 1u);
    EXPECT_FALSE(wrong.bApplied);

    writeSourceAsset(fs::path(fixture.content()), "Textures/taken.png", kTextureB, "Texture");
    const FAssetWriteReport taken = operations.move(
        "ProjectContent://Textures/a.png", "ProjectContent://Textures/taken.png", true);
    EXPECT_EQ(countCode(taken.findings, "TargetExists"), 1u);
    EXPECT_FALSE(taken.bApplied);
    EXPECT_TRUE(fileExists(fs::path(fixture.content()) / "Textures/a.png"));
}

TEST(AssetOperationsTest, RemoveRefusesReferencersUnlessForced)
{
    ScopedRoot fixture;
    buildFixture(fixture.content());
    AssetOperations operations = makeOperations(fixture.content());

    const FAssetWriteReport refused = operations.remove("ProjectContent://Textures/a.png", false);
    EXPECT_TRUE(refused.bRefused);
    EXPECT_GE(refused.referencers.size(), 2u);
    EXPECT_TRUE(fileExists(fs::path(fixture.content()) / "Textures/a.png"));

    const FAssetWriteReport forced = operations.remove("ProjectContent://Textures/a.png", true);
    ASSERT_TRUE(forced.bApplied) << (forced.findings.empty() ? "no finding" : forced.findings.front().message);
    EXPECT_FALSE(fileExists(fs::path(fixture.content()) / "Textures/a.png"));
    EXPECT_FALSE(fileExists(fs::path(fixture.content()) / "Textures/a.png.ya-meta.json"));
    EXPECT_GE(countCode(forced.findings, "UnresolvedReference"), 2u);
}

TEST(AssetOperationsTest, RemoveUnreferencedAssetDeletesSourceAndSidecar)
{
    ScopedRoot fixture;
    buildFixture(fixture.content());
    AssetOperations operations = makeOperations(fixture.content());

    const FAssetWriteReport report = operations.remove("ProjectContent://Textures/b.png", false);
    ASSERT_TRUE(report.bApplied) << (report.findings.empty() ? "no finding" : report.findings.front().message);
    EXPECT_FALSE(fileExists(fs::path(fixture.content()) / "Textures/b.png"));
    EXPECT_FALSE(fileExists(fs::path(fixture.content()) / "Textures/b.png.ya-meta.json"));
    EXPECT_EQ(operations.check().errorCount(), 0u);
}

TEST(AssetOperationsTest, LiveProjectInstanceBlocksMoveAndRemove)
{
    ScopedRoot fixture;
    buildFixture(fixture.content());
    const std::string projectFile = (fs::path(fixture.content()).parent_path() / "Game.yaproject").string();
    AssetOperations   operations  = makeProjectOperations(fixture.content(), projectFile);

    const std::string key      = Os::instanceClaimKey(projectFile, "game");
    uint32_t          ownerPid = 0;
    Os::ProcessLock   holder;
    ASSERT_TRUE(holder.tryAcquire(key, ownerPid));
    ASSERT_TRUE(Os::writeInstanceRecord(Os::FInstanceRecord{
        .key = key, .project = projectFile, .mode = "game", .controlPort = 8123}));

    const FAssetWriteReport blockedMove = operations.move(
        "ProjectContent://Textures/a.png", "ProjectContent://Textures/Moved/a.png", true);
    EXPECT_TRUE(blockedMove.bContentRootInUse);
    EXPECT_EQ(countCode(blockedMove.findings, "ContentRootInUse"), 1u);
    EXPECT_TRUE(fileExists(fs::path(fixture.content()) / "Textures/a.png"));
    EXPECT_FALSE(fileExists(fs::path(fixture.content()) / "Textures/Moved/a.png"));

    const FAssetWriteReport blockedRemove =
        operations.remove("ProjectContent://Textures/a.png", false);
    EXPECT_TRUE(blockedRemove.bContentRootInUse);
    EXPECT_TRUE(fileExists(fs::path(fixture.content()) / "Textures/a.png"));

    holder.release();
    ASSERT_TRUE(Os::removeInstanceRecord(key));
    const FAssetWriteReport allowed = operations.move(
        "ProjectContent://Textures/a.png", "ProjectContent://Textures/Moved/a.png", true);
    EXPECT_TRUE(allowed.bApplied) << (allowed.findings.empty() ? "no finding" : allowed.findings.front().message);
}

TEST(AssetOperationsTest, StaleRecordDoesNotBlockWrite)
{
    ScopedRoot fixture;
    buildFixture(fixture.content());
    const std::string projectFile = (fs::path(fixture.content()).parent_path() / "Game.yaproject").string();
    AssetOperations   operations  = makeProjectOperations(fixture.content(), projectFile);

    const std::string key = Os::instanceClaimKey(projectFile, "editor");
    ASSERT_TRUE(Os::writeInstanceRecord(Os::FInstanceRecord{
        .key = key, .project = projectFile, .mode = "editor", .controlPort = 8124}));

    const FAssetWriteReport report = operations.move(
        "ProjectContent://Textures/a.png", "ProjectContent://Textures/Moved/a.png", true);
    EXPECT_TRUE(report.bApplied) << (report.findings.empty() ? "no finding" : report.findings.front().message);
    ASSERT_TRUE(Os::removeInstanceRecord(key));
}


TEST(AssetOperationsTest, EngineContentRootBlocksAnyLiveProjectInstance)
{
    ScopedRoot     fixture;
    const fs::path engineRoot    = fs::path(fixture.content()).parent_path() / "Engine";
    const fs::path engineContent = engineRoot / "Content";
    writeSourceAsset(engineContent, "Textures/e.png", kTextureA, "Texture");

    AssetOperations::FOptions options;
    options.contentRoot = engineContent.string();
    options.projectRoot = engineContent.string();
    options.engineRoot  = engineRoot.string();
    AssetOperations operations(std::move(options));

    const std::string key      = Os::instanceClaimKey("/tmp/OtherProject.yaproject", "editor");
    uint32_t          ownerPid = 0;
    Os::ProcessLock   holder;
    ASSERT_TRUE(holder.tryAcquire(key, ownerPid));
    ASSERT_TRUE(Os::writeInstanceRecord(Os::FInstanceRecord{
        .key = key, .project = "/tmp/OtherProject.yaproject", .mode = "editor", .controlPort = 7777}));

    const FAssetWriteReport blocked = operations.move(
        "Engine://Content/Textures/e.png", "Engine://Content/Textures/Moved/e.png", true);
    EXPECT_TRUE(blocked.bContentRootInUse)
        << (blocked.findings.empty() ? "no finding" : blocked.findings.front().code + ": " + blocked.findings.front().message);
    EXPECT_EQ(countCode(blocked.findings, "ContentRootInUse"), 1u);
    EXPECT_TRUE(fileExists(engineContent / "Textures/e.png"));

    holder.release();
    ASSERT_TRUE(Os::removeInstanceRecord(key));
}

TEST(AssetOperationsTest, LiveInstanceWarnsReadsWithoutRefusing)
{
    ScopedRoot fixture;
    buildFixture(fixture.content());
    const std::string projectFile = (fs::path(fixture.content()).parent_path() / "Game.yaproject").string();
    AssetOperations   operations  = makeProjectOperations(fixture.content(), projectFile);

    const std::string key      = Os::instanceClaimKey(projectFile, "editor");
    uint32_t          ownerPid = 0;
    Os::ProcessLock   holder;
    ASSERT_TRUE(holder.tryAcquire(key, ownerPid));
    ASSERT_TRUE(Os::writeInstanceRecord(Os::FInstanceRecord{
        .key = key, .project = projectFile, .mode = "editor", .controlPort = 8125}));

    const FAssetCheckReport check = operations.check();
    EXPECT_EQ(check.errorCount(), 0u);
    EXPECT_EQ(countCode(check.findings, "LiveInstance"), 1u);

    const FAssetWhereReport where = operations.where("ProjectContent://Textures/a.png");
    ASSERT_TRUE(where.bFound);
    EXPECT_EQ(countCode(where.findings, "LiveInstance"), 1u);

    holder.release();
    ASSERT_TRUE(Os::removeInstanceRecord(key));
}

namespace
{
fs::path externalEngineRoot(const ScopedRoot& fixture)
{
    return fs::path(fixture.content()).parent_path() / "Engine";
}

AssetOperations makeExternalOperations(const ScopedRoot& fixture, const fs::path& engineRoot)
{
    AssetOperations::FOptions options;
    options.contentRoot = fixture.content();
    options.projectRoot = fs::path(fixture.content()).parent_path().string();
    options.engineRoot  = engineRoot.string();
    return AssetOperations(std::move(options));
}

void writeExternalMeta(const fs::path& projectRoot, const std::string& mountRelative, const AssetMeta& meta)
{
    meta.saveToFile((projectRoot / ".ya-meta" / (mountRelative + ".ya-meta.json")).string());
}
} // namespace

TEST(AssetOperationsTest, CheckIncludesExternalIdentityWithoutErrors)
{
    ScopedRoot fixture;
    const fs::path engineRoot = externalEngineRoot(fixture);
    const fs::path source = engineRoot / "ThirdParty" / "Models" / "box.png";
    writeText(source, "png");

    AssetMeta meta;
    meta.type = "texture";
    meta.uuid = AssetId::generate();
    const fs::path projectRoot = fs::path(fixture.content()).parent_path();
    writeExternalMeta(projectRoot, "Engine/ThirdParty/Models/box.png", meta);

    writeText(fs::path(fixture.content()) / "Tilesets" / "town.yatileset.json",
              tilesetDocument(meta.uuid.toString(), "Engine://ThirdParty/Models/box.png"));

    AssetOperations operations = makeExternalOperations(fixture, engineRoot);
    const FAssetCheckReport report = operations.check();
    EXPECT_EQ(report.errorCount(), 0u)
        << (report.findings.empty() ? "no finding" : report.findings.front().code + ": " + report.findings.front().message);
    EXPECT_EQ(report.warningCount(), 0u);
    EXPECT_NE(report.assetCount, 0u);
    EXPECT_EQ(report.edgeCount, 1u);

}

TEST(AssetOperationsTest, CheckExternalOverrideReportsUpstreamChangedAsWarning)
{
    ScopedRoot fixture;
    const fs::path engineRoot = externalEngineRoot(fixture);
    const fs::path source = engineRoot / "Content" / "Textures" / "shared.png";
    writeText(source, "png");

    AssetMeta upstream;
    upstream.type = "texture";
    upstream.uuid = AssetId::generate();
    upstream.settings["srgb"] = true;
    upstream.saveToFile(AssetMeta::metaPathFor(source.string()));

    AssetMeta overrideMeta;
    overrideMeta.type = "texture";
    overrideMeta.uuid = upstream.uuid;
    overrideMeta.bOverride = true;
    overrideMeta.basedOn = AssetMeta::stableHash(upstream);
    const fs::path projectRoot = fs::path(fixture.content()).parent_path();
    writeExternalMeta(projectRoot, "Engine/Content/Textures/shared.png", overrideMeta);

    upstream.settings["mipmaps"] = true;
    upstream.saveToFile(AssetMeta::metaPathFor(source.string()));

    AssetOperations operations = makeExternalOperations(fixture, engineRoot);
    const FAssetCheckReport report = operations.check();
    EXPECT_EQ(report.errorCount(), 0u);
    EXPECT_EQ(countCode(report.findings, "UpstreamChanged"), 1u);

}

TEST(AssetOperationsTest, RemoveExternalAssetDeletesOnlyProjectSidecar)
{
    ScopedRoot fixture;
    const fs::path engineRoot = externalEngineRoot(fixture);
    const fs::path source = engineRoot / "ThirdParty" / "Models" / "box.png";
    writeText(source, "png");

    AssetMeta meta;
    meta.type = "texture";
    meta.uuid = AssetId::generate();
    const fs::path projectRoot = fs::path(fixture.content()).parent_path();
    const fs::path sidecar = projectRoot / ".ya-meta" / "Engine" / "ThirdParty" / "Models" /
                             "box.png.ya-meta.json";
    writeExternalMeta(projectRoot, "Engine/ThirdParty/Models/box.png", meta);
    ASSERT_TRUE(fs::exists(sidecar));

    AssetOperations operations = makeExternalOperations(fixture, engineRoot);
    const FAssetWriteReport report = operations.remove("Engine://ThirdParty/Models/box.png", false);
    EXPECT_TRUE(report.bApplied) << (report.findings.empty() ? "no finding" : report.findings.front().code + ": " + report.findings.front().message);
    EXPECT_TRUE(fs::exists(source));
    EXPECT_FALSE(fs::exists(sidecar));

}

TEST(AssetOperationsTest, CheckExternalSidecarWithoutSourceIsAnError)
{
    ScopedRoot fixture;
    const fs::path engineRoot = externalEngineRoot(fixture);
    fs::create_directories(engineRoot / "ThirdParty" / "Models");
    const fs::path projectRoot = fs::path(fixture.content()).parent_path();

    AssetMeta meta;
    meta.type = "texture";
    meta.uuid = AssetId::generate();
    writeExternalMeta(projectRoot, "Engine/ThirdParty/Models/missing.png", meta);

    AssetOperations operations = makeExternalOperations(fixture, engineRoot);
    const FAssetCheckReport report = operations.check();
    EXPECT_EQ(countCode(report.findings, "SidecarWithoutSource"), 1u);
    EXPECT_GE(report.errorCount(), 1u);

}

} // namespace ya
