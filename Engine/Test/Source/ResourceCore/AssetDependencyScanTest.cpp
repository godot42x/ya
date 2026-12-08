#include "Resource/Core/Meta/AssetDependencyScan.h"

#include "Resource/Core/Meta/AssetIndex.h"
#include "Resource/Core/Meta/AssetMeta.h"
#include "Resource/Core/Meta/AssetRegistry.h"
#include "Core/System/VirtualFileSystem.h"

#include "Core/System/VirtualFileSystem.h"

#include "Core/Common/AssetDependencyProducer.h"
#include "Core/Common/AssetId.h"
#include "Core/Common/AssetRef.h"
#include "Core/Common/AssetTypeRegistry.h"
#include "Core/Reflection/Reflection.h"
#include "Core/Reflection/ValueFacets.h"
#include "Core/TypeIndex.h"

#include <reflects-core/lib.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using ya::AssetDependencyDiagnostic;
using ya::AssetDependencyReport;
using ya::AssetId;
using ya::AssetIndex;
using ya::AssetMeta;
using ya::AssetNodeKey;
using ya::AssetRegistry;
using ya::EAssetDependencyDiagnosticCode;
using ya::TextureRef;

namespace
{
namespace fs = std::filesystem;

// One reflected authoring component: three texture fields and one that names a
// uuid nobody declares. The scan classifies these because the reflection
// registry says the field type is an asset ref, not because of their names.
struct ScanTestSlots
{
    YA_REFLECT_BEGIN(ScanTestSlots)
    YA_REFLECT_FIELD(_albedo)
    YA_REFLECT_FIELD(_normal)
    YA_REFLECT_FIELD(_emissive)
    YA_REFLECT_FIELD(_missing)
    YA_REFLECT_END()

    TextureRef _albedo;
    TextureRef _normal;
    TextureRef _emissive;
    TextureRef _missing;
};

// A component that writes its own JSON: the scan must say it cannot classify it
// instead of reporting zero references.
struct ScanTestOpaque
{
    YA_REFLECT_BEGIN(ScanTestOpaque)
    YA_REFLECT_END()
};

class ScopedCurrentPath
{
  public:
    explicit ScopedCurrentPath(const fs::path& path)
        : _original(fs::current_path())
    {
        fs::current_path(path);
    }

    ~ScopedCurrentPath()
    {
        restore();
    }

    void restore()
    {
        if (_original.empty()) {
            return;
        }
        std::error_code error;
        fs::current_path(_original, error);
        _original.clear();
    }

    ScopedCurrentPath(const ScopedCurrentPath&)            = delete;
    ScopedCurrentPath& operator=(const ScopedCurrentPath&) = delete;

  private:
    fs::path _original;
};

void writeText(const fs::path& path, const std::string& text)
{
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    out << text;
}

AssetId writeSourceAsset(const fs::path& sourcePath, const std::string& type, const std::string& bytes)
{
    writeText(sourcePath, bytes);
    AssetMeta meta;
    meta.type = type;
    meta.uuid = AssetId::generate();
    meta.saveToFile(AssetMeta::metaPathFor(sourcePath.string()));
    return meta.uuid;
}

fs::path makeRoot(const std::string& tag)
{
    const fs::path root =
        fs::temp_directory_path() / ("ya-asset-deps-" + tag + "-" + AssetId::generate().toString());
    fs::create_directories(root);
    return root;
}

nlohmann::json textureRef(const AssetId& uuid)
{
    nlohmann::json ref = nlohmann::json::object();
    ref["uuid"]        = uuid.toString();
    return ref;
}

nlohmann::json documentHead(const char* type, uint32_t version, const AssetId& uuid)
{
    nlohmann::json document = nlohmann::json::object();
    document["type"]        = type;
    document["version"]     = version;
    document["uuid"]        = uuid.toString();
    return document;
}

struct GraphFixture
{
    fs::path root;
    AssetId  albedo;
    AssetId  normal;
    AssetId  emissive;
    AssetId  dangling;
    AssetId  tileset;
    AssetId  spriteSet;
    AssetId  playerScript;
};

// A content root that exercises all five producers plus one dangling uuid:
//  - Main.scene.json references three textures and one unknown uuid
//  - town.yatileset.json and hero.yaanim.json both name the albedo texture
//  - HUD.yaui.json names its behaviour script by mount literal
//  - Player.lua names assets (b.png and a.png) and a plain file (Notes.txt)
GraphFixture makeGraphFixture()
{
    GraphFixture   fixture;
    fixture.root           = makeRoot("graph");
    const fs::path content = fixture.root / "Content";

    fixture.albedo   = writeSourceAsset(content / "Textures" / "a.png", "Texture", "a");
    fixture.normal   = writeSourceAsset(content / "Textures" / "b.png", "Texture", "b");
    fixture.emissive = writeSourceAsset(content / "Textures" / "c.png", "Texture", "c");
    fixture.dangling = AssetId::generate();

    nlohmann::json slots = nlohmann::json::object();
    slots["_albedo"]     = textureRef(fixture.albedo);
    slots["_normal"]     = textureRef(fixture.normal);
    slots["_emissive"]   = textureRef(fixture.emissive);
    slots["_missing"]    = textureRef(fixture.dangling);

    nlohmann::json components   = nlohmann::json::object();
    components["ScanTestSlots"] = slots;
    nlohmann::json entity       = nlohmann::json::object();
    entity["components"]        = components;

    nlohmann::json widgetEntry = nlohmann::json::object();
    widgetEntry["entryId"]     = "HUD";
    widgetEntry["document"]    = "ProjectContent://UI/HUD.yaui.json";

    nlohmann::json scene   = nlohmann::json::object();
    scene["name"]          = "DependencyScanFixture";
    scene["version"]       = 1;
    scene["entities"]      = nlohmann::json::array({entity});
    scene["widgetEntries"] = nlohmann::json::array({widgetEntry});
    writeText(content / "Scenes" / "Main.scene.json", scene.dump(2));

    fixture.tileset       = AssetId::generate();
    nlohmann::json tileset = documentHead("Tileset", 1, fixture.tileset);
    tileset["atlas"]       = textureRef(fixture.albedo);
    tileset["tileWidth"]   = 16;
    tileset["tileHeight"]  = 16;
    tileset["columns"]     = 4;
    writeText(content / "Tilesets" / "town.yatileset.json", tileset.dump(2));

    fixture.spriteSet        = AssetId::generate();
    nlohmann::json spriteSet = documentHead("SpriteAnimationSet", 1, fixture.spriteSet);
    spriteSet["atlas"]       = textureRef(fixture.albedo);
    spriteSet["columns"]     = 4;
    spriteSet["rows"]        = 1;
    writeText(content / "Animations" / "hero.yaanim.json", spriteSet.dump(2));

    nlohmann::json uiBase      = nlohmann::json::object();
    uiBase["_name"]            = "HUD";
    nlohmann::json uiBaseMap   = nlohmann::json::object();
    uiBaseMap["UIElement"]     = uiBase;
    nlohmann::json uiFields    = nlohmann::json::object();
    uiFields["__base__"]       = uiBaseMap;
    nlohmann::json uiBehavior  = nlohmann::json::object();
    uiBehavior["type"]         = "script.lua";
    nlohmann::json uiBehaviorData = nlohmann::json::object();
    uiBehaviorData["script"]   = "ProjectContent://UI/HUD.lua";
    uiBehavior["data"]         = uiBehaviorData;

    nlohmann::json yaui  = nlohmann::json::object();
    yaui["version"]      = 2;
    yaui["typeId"]       = "engine.panel";
    yaui["fields"]       = uiFields;
    yaui["behaviors"]    = nlohmann::json::array({uiBehavior});
    yaui["children"]     = nlohmann::json::array();
    writeText(content / "UI" / "HUD.yaui.json", yaui.dump(2));

    fixture.playerScript = writeSourceAsset(
        content / "Scripts" / "Player.lua", "lua",
        "local sheet = \"ProjectContent://Textures/b.png\"\nlocal notes = \"ProjectContent://Notes.txt\"\n"
        "local icon = AssetPath.Project(\"Textures/a.png\")\n");

    return fixture;
}

std::size_t countDiagnostics(const AssetDependencyReport& report, EAssetDependencyDiagnosticCode code)
{
    std::size_t count = 0;
    for (const AssetDependencyDiagnostic& diagnostic : report.diagnostics) {
        if (diagnostic.code == code) {
            ++count;
        }
    }
    return count;
}

const AssetDependencyDiagnostic* findDiagnostic(const AssetDependencyReport&  report,
                                                 EAssetDependencyDiagnosticCode code)
{
    for (const AssetDependencyDiagnostic& diagnostic : report.diagnostics) {
        if (diagnostic.code == code) {
            return &diagnostic;
        }
    }
    return nullptr;
}

bool containsEdge(const AssetIndex& index, const AssetNodeKey& owner, const AssetNodeKey& target)
{
    const AssetIndex::Edges edges = index.dependenciesOf(owner);
    return std::find(edges.begin(), edges.end(), target) != edges.end();
}

bool mentions(const std::string& text, const std::string& needle)
{
    return text.find(needle) != std::string::npos;
}

} // namespace

TEST(AssetDependencyScanTest, ScansAllFiveProducersIntoOneGraph)
{
    const GraphFixture     fixture = makeGraphFixture();
    ScopedCurrentPath cwd(fixture.root);

    // The scan resolves spellings through the mount table, so the fixture mounts
    // its own project the way a runtime would.
    VirtualFileSystem vfs;
    ya::mountProjectMounts(vfs, ".", "Content", (fixture.root / "Engine").string());

    AssetRegistry registry;
    registry.setMountTable(&vfs);
    ASSERT_TRUE(registry.scanRoots({"Content"}));
    ASSERT_EQ(registry.diagnosticCount(), 0u);

    AssetIndex index;
    const AssetDependencyReport report = ya::scanRegisteredAssetDependencies(
        registry, index, {"Content/Scenes/Main.scene.json", "Content/UI/HUD.yaui.json"});

    const AssetNodeKey sceneNode    = AssetNodeKey::ofPath("ProjectContent://Scenes/Main.scene.json");
    const AssetNodeKey yauiNode     = AssetNodeKey::ofPath("ProjectContent://UI/HUD.yaui.json");
    const AssetNodeKey albedoNode   = AssetNodeKey::ofAsset(fixture.albedo);
    const AssetNodeKey normalNode   = AssetNodeKey::ofAsset(fixture.normal);
    const AssetNodeKey emissiveNode = AssetNodeKey::ofAsset(fixture.emissive);

    // The scene declares three texture references, one dangling uuid and its UI
    // document.
    EXPECT_EQ(index.dependenciesOf(sceneNode).size(), 5u);
    EXPECT_TRUE(containsEdge(index, sceneNode, albedoNode));
    EXPECT_TRUE(containsEdge(index, sceneNode, normalNode));
    EXPECT_TRUE(containsEdge(index, sceneNode, emissiveNode));
    EXPECT_TRUE(containsEdge(index, sceneNode, AssetNodeKey::ofAsset(fixture.dangling)));
    EXPECT_TRUE(containsEdge(index, sceneNode, yauiNode));

    // The albedo texture is referenced by three owners: the scene, the tileset
    // document and the sprite animation set document.
    EXPECT_EQ(index.referencersOf(albedoNode).size(), 4u);
    EXPECT_TRUE(containsEdge(index, AssetNodeKey::ofAsset(fixture.tileset), albedoNode));
    EXPECT_TRUE(containsEdge(index, AssetNodeKey::ofAsset(fixture.spriteSet), albedoNode));

    // .yaui: its behaviour payload names the script by mount literal.
    EXPECT_EQ(index.dependenciesOf(yauiNode).size(), 1u);
    EXPECT_TRUE(containsEdge(index, yauiNode, AssetNodeKey::ofPath("ProjectContent://UI/HUD.lua")));

    // .lua: mount literals and AssetPath.* calls that name existing assets become
    // those assets; the one that names no asset stays a path node.
    const AssetNodeKey scriptNode = AssetNodeKey::ofAsset(fixture.playerScript);
    EXPECT_EQ(index.dependenciesOf(scriptNode).size(), 3u);
    EXPECT_TRUE(containsEdge(index, scriptNode, normalNode));
    EXPECT_TRUE(containsEdge(index, scriptNode, AssetNodeKey::ofPath("ProjectContent://Notes.txt")));
    EXPECT_TRUE(containsEdge(index, scriptNode, albedoNode));

    // Exactly one diagnostic: the uuid nobody declares. It is reported and the
    // edge is kept, because the file does say it.
    EXPECT_EQ(report.diagnosticCount(), 1u);
    const AssetDependencyDiagnostic* dangling =
        findDiagnostic(report, EAssetDependencyDiagnosticCode::UnresolvedReference);
    ASSERT_NE(dangling, nullptr);
    EXPECT_TRUE(mentions(dangling->message, fixture.dangling.toString()));
    EXPECT_TRUE(mentions(dangling->origin, "_missing"));

    // Ten edges: five from the scene, one each from the tileset document, the
    // sprite set document and the UI document, two from the script. The three
    // textures are registry records with no producing format, so they contribute
    // no owner node (a texture is not a referrer).
    EXPECT_EQ(report.edgeCount, 11u);
    EXPECT_TRUE(index.dependenciesOf(AssetNodeKey::ofPath("ProjectContent://Textures/a.png")).empty());

    cwd.restore();
    fs::remove_all(fixture.root);
}

TEST(AssetDependencyScanTest, DocumentWithoutProducerIsADiagnosticNotAnEmptyEdgeSet)
{
    // A registered native document type with no producer: the fail-closed case.
    // Registration is the only coverage authority, so a missing producer shows up
    // here instead of as "this document references nothing".
    static const bool bRegistered = [] {
        ya::AssetTypeDesc desc;
        desc.name            = "DependencyScanTestDocument";
        desc.displayName      = "Dependency scan test document";
        desc.extensions       = {".yascan.json"};
        desc.isDocument      = true;
        desc.documentVersion = 1;
        ya::AssetTypeRegistry::get().registerType(std::move(desc));
        return true;
    }();
    (void)bRegistered;

    const fs::path          root = makeRoot("missing-producer");
    ScopedCurrentPath cwd(root);

    const AssetId  documentUuid = AssetId::generate();
    nlohmann::json document     = documentHead("DependencyScanTestDocument", 1, documentUuid);
    writeText(root / "Content" / "Docs" / "unproduced.yascan.json", document.dump(2));

    AssetRegistry registry;
    ASSERT_TRUE(registry.scanRoots({"Content"}));
    ASSERT_EQ(registry.diagnosticCount(), 0u);

    AssetIndex                   index;
    const AssetDependencyReport  report = ya::scanRegisteredAssetDependencies(registry, index);

    EXPECT_EQ(countDiagnostics(report, EAssetDependencyDiagnosticCode::MissingProducer), 1u);
    EXPECT_FALSE(report.clean());
    // No owner entry: the scan states coverage is unknown instead of claiming the
    // document has no references.
    EXPECT_TRUE(index.dependenciesOf(AssetNodeKey::ofAsset(documentUuid)).empty());
    EXPECT_TRUE(index.nodes().empty());

    cwd.restore();
    fs::remove_all(root);
}

TEST(AssetDependencyScanTest, UnregisteredComponentAndOpaquePayloadAreDiagnostics)
{
    ya::reflection::ensureRegistryReady();
    refl::TypeRegistry::instance().setFacet<ya::reflection::FComponentJsonFacet>(
        ya::type_index_v<ScanTestOpaque>, ya::reflection::FComponentJsonFacet{.bUseReflection = false});

    const fs::path          root = makeRoot("unregistered");
    ScopedCurrentPath cwd(root);

    nlohmann::json opaque       = nlohmann::json::object();
    opaque["script"]            = "Content/Scripts/Opaque.lua";
    nlohmann::json components   = nlohmann::json::object();
    components["MissingComponent"] = nlohmann::json::object();
    components["ScanTestOpaque"]   = opaque;
    nlohmann::json entity          = nlohmann::json::object();
    entity["components"]           = components;
    nlohmann::json scene           = nlohmann::json::object();
    scene["version"]               = 1;
    scene["entities"]              = nlohmann::json::array({entity});
    writeText(root / "Content" / "Scenes" / "Opaque.scene.json", scene.dump(2));

    AssetRegistry registry;
    ASSERT_TRUE(registry.scanRoots({"Content"}));

    AssetIndex                  index;
    const AssetDependencyReport report =
        ya::scanRegisteredAssetDependencies(registry, index, {"Content/Scenes/Opaque.scene.json"});

    EXPECT_EQ(countDiagnostics(report, EAssetDependencyDiagnosticCode::UnregisteredSchema), 1u);
    EXPECT_EQ(countDiagnostics(report, EAssetDependencyDiagnosticCode::UnclassifiedPayload), 1u);
    // The opaque component names a script by mount literal, but the scan must not
    // guess at a payload it cannot classify.
    EXPECT_TRUE(index.dependenciesOf(AssetNodeKey::ofPath("Content/Scenes/Opaque.scene.json")).empty());

    cwd.restore();
    fs::remove_all(root);
}

TEST(AssetDependencyScanTest, RescanIsIdempotentAndDeletedDeclarationsDropEdges)
{
    const GraphFixture      fixture = makeGraphFixture();
    ScopedCurrentPath cwd(fixture.root);

    AssetRegistry registry;
    ASSERT_TRUE(registry.scanRoots({"Content"}));

    const std::vector<std::string> owners = {"Content/Scenes/Main.scene.json", "Content/UI/HUD.yaui.json"};
    const AssetNodeKey             sceneNode  = AssetNodeKey::ofPath("ProjectContent://Scenes/Main.scene.json");
    const AssetNodeKey             albedoNode = AssetNodeKey::ofAsset(fixture.albedo);

    AssetIndex                 index;
    const AssetDependencyReport first              = ya::scanRegisteredAssetDependencies(registry, index, owners);
    const AssetIndex::Edges     firstSceneEdges    = index.dependenciesOf(sceneNode);
    const std::size_t           firstReferencers   = index.referencersOf(albedoNode).size();
    EXPECT_EQ(firstReferencers, 3u);

    const AssetDependencyReport second = ya::scanRegisteredAssetDependencies(registry, index, owners);
    EXPECT_EQ(second.edgeCount, first.edgeCount);
    EXPECT_EQ(second.diagnosticCount(), first.diagnosticCount());
    EXPECT_EQ(index.dependenciesOf(sceneNode), firstSceneEdges);
    EXPECT_EQ(index.referencersOf(albedoNode).size(), firstReferencers);
    EXPECT_EQ(index.edgeCount(), first.edgeCount);

    // Delete every declaration from the scene: a rescan must drop the edges and
    // the reverse entries, not accumulate them.
    nlohmann::json empty = nlohmann::json::object();
    empty["version"]  = 1;
    empty["entities"] = nlohmann::json::array();
    writeText(fixture.root / "Content" / "Scenes" / "Main.scene.json", empty.dump(2));

    const AssetDependencyReport third = ya::scanRegisteredAssetDependencies(registry, index, owners);
    EXPECT_TRUE(index.dependenciesOf(sceneNode).empty());
    EXPECT_EQ(index.referencersOf(albedoNode).size(), 2u); // tileset and sprite set remain
    EXPECT_EQ(third.diagnosticCount(), 0u);

    cwd.restore();
    fs::remove_all(fixture.root);
}

TEST(AssetDependencyScanTest, ThrowingProducerIsContainedAsADiagnostic)
{
    // A producer reads a file, so it can fail on content it was never meant to
    // see. One broken document must not abort the scan.
    ya::registerAssetDependencyProducer(".deps-scan-throw.json",
                                        [](const ya::AssetDependencyProducerInput&) -> ya::AssetDependencyProducerResult {
                                            throw std::runtime_error("producer exploded");
                                        });

    const fs::path          root = makeRoot("producer-failed");
    ScopedCurrentPath cwd(root);
    writeText(root / "Content" / "Docs" / "broken.deps-scan-throw.json", "{}");

    AssetRegistry registry;
    ASSERT_TRUE(registry.scanRoots({"Content"}));

    AssetIndex                  index;
    const AssetDependencyReport report =
        ya::scanAssetDependencies(registry, index, "Content/Docs/broken.deps-scan-throw.json");

    EXPECT_EQ(countDiagnostics(report, EAssetDependencyDiagnosticCode::ProducerFailed), 1u);
    EXPECT_TRUE(index.dependenciesOf(AssetNodeKey::ofPath("Content/Docs/broken.deps-scan-throw.json")).empty());

    cwd.restore();
    fs::remove_all(root);
}

TEST(AssetDependencyProducerRegistryTest, DuplicateSuffixIsAnError)
{
    const ya::AssetDependencyProducerHandler first = [](const ya::AssetDependencyProducerInput&) {
        ya::AssetDependencyProducerResult result;
        result.issues.push_back(
            ya::AssetDeclarationIssue{ya::EAssetDeclarationIssue::MalformedDocument, "first", "first"});
        return result;
    };
    const ya::AssetDependencyProducerHandler second = [](const ya::AssetDependencyProducerInput&) {
        ya::AssetDependencyProducerResult result;
        result.issues.push_back(
            ya::AssetDeclarationIssue{ya::EAssetDeclarationIssue::MalformedDocument, "second", "second"});
        return result;
    };
    ya::registerAssetDependencyProducer(".deps-scan-dup.json", first);

    // A second producer for one suffix would make coverage depend on link order.
    bool        bThrew = false;
    std::string message;
    try {
        ya::registerAssetDependencyProducer(".deps-scan-dup.json", second);
    }
    catch (const std::exception& error) {
        bThrew  = true;
        message = error.what();
    }
    EXPECT_TRUE(bThrew);
    EXPECT_NE(message.find("duplicate suffix"), std::string::npos) << message;

    // The rejected registration must not replace the installed one.
    const auto produced = ya::produceAssetDependencies({.path = "Content/x.deps-scan-dup.json", .source = "{}"});
    ASSERT_TRUE(produced.has_value());
    ASSERT_EQ(produced->issues.size(), 1u);
    EXPECT_EQ(produced->issues.front().origin, "first");
}

TEST(AssetDependencyProducerRegistryTest, LongestMatchingSuffixWins)
{
    ya::registerAssetDependencyProducer(".inner.json", [](const ya::AssetDependencyProducerInput&) {
        ya::AssetDependencyProducerResult result;
        result.issues.push_back(
            ya::AssetDeclarationIssue{ya::EAssetDeclarationIssue::MalformedDocument, "short", "short"});
        return result;
    });
    ya::registerAssetDependencyProducer(".split.inner.json", [](const ya::AssetDependencyProducerInput&) {
        ya::AssetDependencyProducerResult result;
        result.issues.push_back(
            ya::AssetDeclarationIssue{ya::EAssetDeclarationIssue::MalformedDocument, "long", "long"});
        return result;
    });

    EXPECT_TRUE(ya::hasAssetDependencyProducer("Content/one.split.inner.json"));
    EXPECT_TRUE(ya::hasAssetDependencyProducer("Content/two.inner.json"));
    EXPECT_FALSE(ya::hasAssetDependencyProducer("Content/three.txt"));

    const auto longMatch = ya::produceAssetDependencies({.path = "Content/one.split.inner.json", .source = "{}"});
    ASSERT_TRUE(longMatch.has_value());
    ASSERT_EQ(longMatch->issues.size(), 1u);
    EXPECT_EQ(longMatch->issues.front().origin, "long");

    const auto shortMatch = ya::produceAssetDependencies({.path = "Content/two.inner.json", .source = "{}"});
    ASSERT_TRUE(shortMatch.has_value());
    ASSERT_EQ(shortMatch->issues.size(), 1u);
    EXPECT_EQ(shortMatch->issues.front().origin, "short");

    EXPECT_FALSE(ya::produceAssetDependencies({.path = "Content/three.txt", .source = "{}"}).has_value());
}

TEST(AssetDependencyScanTest, KnownGoodDeclarationsBecomeEdgesAndBuildTextDoesNot)
{
    // The two halves of the self-check: a file that declares two mounts gets
    // exactly two path edges from the .lua producer, while a build-script body
    // (a string that names no mount) gets none.
    const fs::path root = makeRoot("known");
    const fs::path good = root / "Content" / "Scripts" / "Good.lua";
    writeText(good, R"lua(local a = "ProjectContent://Textures/a.png"
local b = "ProjectContent://Notes.txt"
)lua");
    const fs::path bad = root / "Content" / "Scripts" / "Bad.lua";
    writeText(bad, R"lua(local build = "xmake b ya-engine"
local bare = "not/a/mount"
local text = [[xmake -P . b ya-engine]]
)lua");
    AssetRegistry registry;
    AssetIndex    index;
    const AssetDependencyReport goodReport = ya::scanAssetDependencies(registry, index, good.string());
    EXPECT_EQ(goodReport.edgeCount, 2u);
    ASSERT_EQ(goodReport.ownerEdges.size(), 1u);
    EXPECT_EQ(goodReport.ownerEdges.front().producer, ".lua");
    EXPECT_TRUE(goodReport.diagnostics.empty());

    const AssetDependencyReport badReport = ya::scanAssetDependencies(registry, index, bad.string());
    EXPECT_EQ(badReport.edgeCount, 0u);
    ASSERT_EQ(badReport.ownerEdges.size(), 1u);
    EXPECT_EQ(badReport.ownerEdges.front().producer, ".lua");
    EXPECT_TRUE(badReport.diagnostics.empty());

    fs::remove_all(root);
}

TEST(AssetDependencyScanTest, AssetPathToUnownedTextureIsUnresolvedReference)
{
    const fs::path root    = makeRoot("unowned-texture");
    const fs::path content = root / "Content";
    writeText(content / "Textures" / "loose.png", "png");
    const fs::path script = content / "Scripts" / "UseIt.lua";
    writeText(script, R"lua(local texture = AssetPath.Project("Textures/loose.png")
)lua");

    VirtualFileSystem vfs;
    ya::mountProjectMounts(vfs, root, content, root / "Engine");
    AssetRegistry registry;
    registry.setMountTable(&vfs);
    AssetIndex index;

    const AssetDependencyReport report = ya::scanAssetDependencies(registry, index, script.string());
    EXPECT_EQ(countDiagnostics(report, EAssetDependencyDiagnosticCode::UnresolvedReference), 1u);
    ASSERT_NE(findDiagnostic(report, EAssetDependencyDiagnosticCode::UnresolvedReference), nullptr);
    EXPECT_TRUE(mentions(findDiagnostic(report, EAssetDependencyDiagnosticCode::UnresolvedReference)->message, "no identity"));

    fs::remove_all(root);
}

TEST(AssetDependencyScanTest, AssetPathEngineNamesTheContentSpelling)
{
    const fs::path root    = makeRoot("engine-spelling");
    const fs::path content = root / "Content";
    writeText(root / "Engine" / "Content" / "TestTextures" / "probe.png", "png");
    const fs::path script = content / "Scripts" / "UseEngine.lua";
    writeText(script, R"lua(local texture = AssetPath.Engine("TestTextures/probe.png")
)lua");

    VirtualFileSystem vfs;
    ya::mountProjectMounts(vfs, root, content, root / "Engine");
    AssetRegistry registry;
    registry.setMountTable(&vfs);
    AssetIndex index;

    const AssetDependencyReport report = ya::scanAssetDependencies(registry, index, script.string());
    EXPECT_EQ(countDiagnostics(report, EAssetDependencyDiagnosticCode::UnresolvedReference), 1u);
    const AssetNodeKey expected = AssetNodeKey::ofPath("Engine://Content/TestTextures/probe.png");
    const std::vector<AssetNodeKey> nodes = index.nodes();
    EXPECT_NE(std::find(nodes.begin(), nodes.end(), expected), nodes.end());

    fs::remove_all(root);
}
