#include "Resource/Core/Meta/AssetImport.h"
#include "Resource/Core/Meta/AssetMeta.h"
#include "Resource/Core/Material/MaterialDocument.h"
#include "Resource/Core/Material/MaterialFamilies.h"
#include "Resource/Core/Meta/AssetDecoder.h"
#include "Resource/Core/Skeleton.h"
#include "Resource/Core/Meta/AssetRegistry.h"
#include "Scene/Serialization/PrefabDocument.h"
#include "Resource/Core/Tooling/AssetOperations.h"
#include "Resource/Core/Meta/AssetDependencyScan.h"
#include "Resource/Core/Meta/AssetIndex.h"
#include "Resource/Core/Meta/DerivedCache.h"
#include "Resource/Import/GltfAssetImporter.h"
#include "Core/System/VirtualFileSystem.h"

#include <algorithm>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <cstdint>

#include <filesystem>
#include <fstream>
#include <string>

// A process id names a scratch directory; POSIX and Windows spell the call
// differently, and neither header is portable.
#if defined(_WIN32)
#include <process.h>
#define YA_TEST_GETPID() ::_getpid()
#else
#include <unistd.h>
#define YA_TEST_GETPID() ::getpid()
#endif

namespace ya
{
namespace
{
namespace fs = std::filesystem;

constexpr const char* kSourceUuid = "aaaaaaaa-bbbb-4ccc-8ddd-eeeeeeeeeeee";

fs::path fixtureRoot()
{
    return fs::path("Engine/Test/Fixture/AssetClosure");
}

struct FWorkspace
{
    fs::path root;
    fs::path source;
    fs::path sidecar;
    fs::path derived;

    ~FWorkspace()
    {
        std::error_code ec;
        fs::remove_all(root, ec);
    }
};

std::unique_ptr<FWorkspace> makeWorkspace(const std::string& fixture, const std::string& suffix = "")
{
    auto workspace = std::make_unique<FWorkspace>();
    workspace->root = fs::temp_directory_path() /
                      ("ya-gltf-import-" + std::to_string(YA_TEST_GETPID()) + "-" + fixture + suffix);
    std::error_code ec;
    fs::remove_all(workspace->root, ec);
    fs::create_directories(workspace->root);
    fs::copy_file(fixtureRoot() / "Shared.png", workspace->root / "Shared.png", fs::copy_options::overwrite_existing);
    fs::copy_file(fixtureRoot() / "Shared.png.ya-meta.json", workspace->root / "Shared.png.ya-meta.json",
                  fs::copy_options::overwrite_existing);
    fs::copy_file(fixtureRoot() / fixture, workspace->root / fixture, fs::copy_options::overwrite_existing);
    workspace->source  = workspace->root / fixture;
    workspace->sidecar = workspace->source.string() + ".ya-meta.json";
    workspace->derived = workspace->root / "Derived";
    AssetMeta meta;
    meta.type = "gltf";
    std::string uuidError;
    EXPECT_TRUE(AssetId::parse(kSourceUuid, meta.uuid, uuidError)) << uuidError;
    meta.settings = {{"materialFamily", "pbr"}, {"flipTextureV", false}};
    meta.saveToFile(workspace->sidecar.string());
    return workspace;
}


std::string encodeBase64(const std::vector<unsigned char>& bytes)
{
    static constexpr char table[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    size_t i = 0;
    while (i + 2 < bytes.size()) {
        const uint32_t value = (static_cast<uint32_t>(bytes[i]) << 16) |
                               (static_cast<uint32_t>(bytes[i + 1]) << 8) | bytes[i + 2];
        out.push_back(table[(value >> 18) & 63]);
        out.push_back(table[(value >> 12) & 63]);
        out.push_back(table[(value >> 6) & 63]);
        out.push_back(table[value & 63]);
        i += 3;
    }
    if (i < bytes.size()) {
        const uint32_t value = static_cast<uint32_t>(bytes[i]) << 16 |
                               (i + 1 < bytes.size() ? static_cast<uint32_t>(bytes[i + 1]) << 8 : 0);
        out.push_back(table[(value >> 18) & 63]);
        out.push_back(table[(value >> 12) & 63]);
        out.push_back(i + 1 < bytes.size() ? table[(value >> 6) & 63] : '=');
        out.push_back('=');
    }
    return out;
}

AssetRecord loadRecord(const FWorkspace& workspace)
{
    AssetRecord record;
    record.uuid        = AssetMeta::loadFromFile(workspace.sidecar.string()).uuid;
    record.type        = "gltf";
    record.sourcePath  = workspace.source.string();
    record.sidecarPath = workspace.sidecar.string();
    record.hasSidecar  = true;
    record.hasSource   = true;
    record.meta        = AssetMeta::loadFromFile(workspace.sidecar.string());
    return record;
}

FAssetImportResult importOnce(const FWorkspace& workspace, bool force = false)
{
    DerivedCache cache(workspace.derived);
    AssetRecord  record = loadRecord(workspace);
    return AssetImportService::importAsset(record, record.sourcePath, cache, force);
}

std::map<std::string, FDerivedProduct> loadProducts(const FWorkspace& workspace, std::string& generation)
{
    DerivedCache cache(workspace.derived);
    AssetRecord  record = loadRecord(workspace);
    FDerivedCurrent current;
    FDerivedManifest manifest;
    std::string error;
    EXPECT_TRUE(cache.loadCurrent(record.uuid, current, error)) << error;
    EXPECT_TRUE(cache.loadManifest(record.uuid, current, manifest, error)) << error;
    generation = current.generation;
    std::map<std::string, FDerivedProduct> byLabel;
    for (const auto& [uuid, product] : manifest.products) {
        byLabel.emplace(product.label, product);
    }
    return byLabel;
}

TEST(GltfAssetImportTest, StaticProducesContractProductsAndLabels)
{
    registerGltfAssetImporter();
    auto workspace = makeWorkspace("Static.gltf");
    const FAssetImportResult result = importOnce(*workspace);
    ASSERT_TRUE(result.error.empty()) << result.error;
    EXPECT_TRUE(result.bImported);

    std::string generation;
    const auto  products = loadProducts(*workspace, generation);
    ASSERT_EQ(products.size(), 3u);
    EXPECT_TRUE(products.contains("Prefab"));
    EXPECT_TRUE(products.contains("Mesh/BodyMesh"));
    EXPECT_TRUE(products.contains("Material/Skin"));
    EXPECT_EQ(products.at("Prefab").format, "prefab-v1");
    EXPECT_EQ(products.at("Mesh/BodyMesh").format, "glb-v1");
    EXPECT_EQ(products.at("Material/Skin").format, "material-v1");

    const AssetMeta meta = AssetMeta::loadFromFile(workspace->sidecar.string());
    EXPECT_EQ(meta.subassets.size(), 3u);
    EXPECT_TRUE(meta.subassets.contains("Prefab"));
    EXPECT_TRUE(meta.subassets.contains("Mesh/BodyMesh"));
    EXPECT_TRUE(meta.subassets.contains("Material/Skin"));

    const FAssetImportResult second = importOnce(*workspace);
    ASSERT_TRUE(second.error.empty()) << second.error;
    EXPECT_TRUE(second.bUpToDate);
    EXPECT_EQ(AssetMeta::loadFromFile(workspace->sidecar.string()).subassets, meta.subassets);
}

TEST(GltfAssetImportTest, RenameRetiresOldLabelAndKeepsOtherUuids)
{
    registerGltfAssetImporter();
    auto workspace = makeWorkspace("Static.gltf", "-rename");
    ASSERT_TRUE(importOnce(*workspace).error.empty());
    const AssetMeta before = AssetMeta::loadFromFile(workspace->sidecar.string());

    std::ifstream input(workspace->source);
    nlohmann::json document;
    input >> document;
    document["meshes"][0]["name"] = "BodyRenamed";
    std::ofstream(workspace->source) << document.dump(2) << '\n';

    const FAssetImportResult changed = importOnce(*workspace);
    ASSERT_TRUE(changed.error.empty()) << changed.error;
    const AssetMeta after = AssetMeta::loadFromFile(workspace->sidecar.string());
    EXPECT_TRUE(after.subassets.contains("Mesh/BodyRenamed"));
    EXPECT_FALSE(after.subassets.contains("Mesh/BodyMesh"));
    EXPECT_EQ(after.retired.at("Mesh/BodyMesh"), before.subassets.at("Mesh/BodyMesh"));
    EXPECT_EQ(after.subassets.at("Material/Skin"), before.subassets.at("Material/Skin"));
}

TEST(GltfAssetImportTest, SharedExternalTextureResolvesToSidecarUuid)
{
    registerGltfAssetImporter();
    auto workspace = makeWorkspace("Static.gltf", "-texture");
    const FAssetImportResult result = importOnce(*workspace);
    ASSERT_TRUE(result.error.empty()) << result.error;
    const AssetMeta meta = AssetMeta::loadFromFile(workspace->sidecar.string());
    EXPECT_FALSE(meta.subassets.contains("Texture/SharedTex"));
    // The product's material must point at the external texture asset uuid.
    DerivedCache cache(workspace->derived);
    AssetRecord  record = loadRecord(*workspace);
    FDerivedCurrent current;
    FDerivedManifest manifest;
    std::string error;
    ASSERT_TRUE(cache.loadCurrent(record.uuid, current, error));
    ASSERT_TRUE(cache.loadManifest(record.uuid, current, manifest, error));
    const FDerivedProduct* materialProduct = nullptr;
    for (const auto& [uuid, product] : manifest.products) {
        if (product.label == "Material/Skin") materialProduct = &product;
    }
    ASSERT_NE(materialProduct, nullptr);
    fs::path path;
    bool source = false;
    ASSERT_TRUE(cache.productPath(record.uuid, current, *materialProduct, path, source, error));
    std::ifstream material(path);
    nlohmann::json withTexture;
    material >> withTexture;
    EXPECT_EQ(withTexture.at("albedoSlot").at("textureRef").at("uuid"), "11111111-2222-4333-8444-555555555555");
    EXPECT_EQ(withTexture.at("emissiveSlot").at("textureRef").at("uuid"), "11111111-2222-4333-8444-555555555555");
    EXPECT_EQ(withTexture.at("metallicRoughnessSlot").at("textureRef").at("uuid"),
              "11111111-2222-4333-8444-555555555555");
    EXPECT_EQ(withTexture.at("alphaMode"), "MASK");
    EXPECT_NEAR(withTexture.at("alphaCutoff").get<float>(), 0.3f, 1e-5f);
    EXPECT_TRUE(withTexture.at("doubleSided"));
    EXPECT_EQ(withTexture.at("emissiveFactor").size(), 3u);
}

TEST(GltfAssetImportTest, GlbV1ContainsMeshSkinAndAnimation)
{
    registerGltfAssetImporter();
    auto workspace = makeWorkspace("Skinned.gltf", "-skin");
    const FAssetImportResult result = importOnce(*workspace);
    ASSERT_TRUE(result.error.empty()) << result.error;
    const AssetMeta meta = AssetMeta::loadFromFile(workspace->sidecar.string());
    EXPECT_TRUE(meta.subassets.contains("Mesh/BodyMesh"));
    EXPECT_TRUE(meta.subassets.contains("Skin/Rig"));
    EXPECT_TRUE(meta.subassets.contains("Animation/Wave"));
    EXPECT_TRUE(meta.subassets.contains("Prefab"));

    DerivedCache cache(workspace->derived);
    AssetRecord  record = loadRecord(*workspace);
    FDerivedCurrent current;
    FDerivedManifest manifest;
    std::string error;
    ASSERT_TRUE(cache.loadCurrent(record.uuid, current, error));
    ASSERT_TRUE(cache.loadManifest(record.uuid, current, manifest, error));
    const FDerivedProduct* meshProduct = nullptr;
    for (const auto& [uuid, product] : manifest.products) {
        if (product.label == "Mesh/BodyMesh") meshProduct = &product;
    }
    ASSERT_NE(meshProduct, nullptr);
    fs::path path;
    bool source = false;
    ASSERT_TRUE(cache.productPath(record.uuid, current, *meshProduct, path, source, error));
    std::ifstream glb(path, std::ios::binary);
    ASSERT_TRUE(glb.good());
    uint32_t magic = 0, version = 0, total = 0, chunkLength = 0, chunkType = 0;
    glb.read(reinterpret_cast<char*>(&magic), 4);
    glb.read(reinterpret_cast<char*>(&version), 4);
    glb.read(reinterpret_cast<char*>(&total), 4);
    glb.read(reinterpret_cast<char*>(&chunkLength), 4);
    glb.read(reinterpret_cast<char*>(&chunkType), 4);
    ASSERT_EQ(magic, 0x46546C67u);
    ASSERT_EQ(version, 2u);
    std::string jsonText(chunkLength, '\0');
    glb.read(jsonText.data(), static_cast<std::streamsize>(chunkLength));
    const nlohmann::json gltf = nlohmann::json::parse(jsonText);
    EXPECT_EQ(gltf.at("meshes").size(), 1u);
    EXPECT_EQ(gltf.at("skins").size(), 1u);
    EXPECT_EQ(gltf.at("animations").size(), 1u);

    const FDerivedProduct* prefabProduct = nullptr;
    for (const auto& [uuid, product] : manifest.products) {
        if (product.label == "Prefab") prefabProduct = &product;
    }
    ASSERT_NE(prefabProduct, nullptr);
    fs::path prefabPath;
    ASSERT_TRUE(cache.productPath(record.uuid, current, *prefabProduct, prefabPath, source, error));
    std::ifstream prefabInput(prefabPath);
    nlohmann::json prefabJson;
    prefabInput >> prefabJson;
    const auto& nodes = prefabJson.at("nodes");
    bool        hasSkinned = false;
    bool        hasAnimator = false;
    for (const auto& node : nodes) {
        const auto& components = node.at("components");
        hasSkinned = hasSkinned || components.contains("SkinnedMeshRendererComponent");
        hasAnimator = hasAnimator || components.contains("AnimatorComponent");
    }
    EXPECT_TRUE(hasSkinned);
    EXPECT_TRUE(hasAnimator);
}



TEST(GltfAssetImportTest, SharedExternalImageYieldsSameIdentity)
{
    registerGltfAssetImporter();
    auto first  = makeWorkspace("Static.gltf", "-share-a");
    auto second = makeWorkspace("Static.gltf", "-share-b");
    ASSERT_TRUE(importOnce(*first).error.empty());
    ASSERT_TRUE(importOnce(*second).error.empty());

    auto albedoUuid = [](const FWorkspace& workspace) {
        DerivedCache cache(workspace.derived);
        AssetRecord  record = loadRecord(workspace);
        FDerivedCurrent current;
        FDerivedManifest manifest;
        std::string error;
        EXPECT_TRUE(cache.loadCurrent(record.uuid, current, error)) << error;
        EXPECT_TRUE(cache.loadManifest(record.uuid, current, manifest, error)) << error;
        for (const auto& [uuid, product] : manifest.products) {
            if (product.label != "Material/Skin") continue;
            std::filesystem::path path;
            bool source = false;
            EXPECT_TRUE(cache.productPath(record.uuid, current, product, path, source, error)) << error;
            std::ifstream input(path);
            nlohmann::json json;
            input >> json;
            return json.at("albedoSlot").at("textureRef").at("uuid").get<std::string>();
        }
        return std::string{};
    };
    const std::string firstUuid  = albedoUuid(*first);
    const std::string secondUuid = albedoUuid(*second);
    EXPECT_EQ(firstUuid, secondUuid);
    EXPECT_EQ(firstUuid, "11111111-2222-4333-8444-555555555555");
}

TEST(GltfAssetImportTest, RejectsExternalImageOutsideAssetRoot)
{
    registerGltfAssetImporter();
    auto workspace = makeWorkspace("Static.gltf", "-escape");
    std::ifstream input(workspace->source);
    nlohmann::json document;
    input >> document;
    document["images"][0]["uri"] = "../Escape.png";
    std::ofstream(workspace->source) << document.dump(2) << '\n';
    const FAssetImportResult result = importOnce(*workspace);
    EXPECT_FALSE(result.error.empty());
}


TEST(GltfAssetImportTest, EmbeddedImageBecomesTextureProduct)
{
    registerGltfAssetImporter();
    auto workspace = makeWorkspace("Static.gltf", "-embedded");
    std::ifstream input(workspace->source);
    nlohmann::json document;
    input >> document;
    std::ifstream pngInput(workspace->root / "Shared.png", std::ios::binary);
    const std::vector<unsigned char> pngBytes((std::istreambuf_iterator<char>(pngInput)),
                                              std::istreambuf_iterator<char>());
    ASSERT_FALSE(pngBytes.empty());
    document["images"][0] = {
        {"name", "SharedTex"},
        {"mimeType", "image/png"},
        {"uri", "data:image/png;base64," + encodeBase64(pngBytes)}};
    std::ofstream(workspace->source) << document.dump(2) << '\n';
    const FAssetImportResult result = importOnce(*workspace);
    ASSERT_TRUE(result.error.empty()) << result.error;
    const AssetMeta meta = AssetMeta::loadFromFile(workspace->sidecar.string());
    EXPECT_TRUE(meta.subassets.contains("Texture/SharedTex"));
    std::string generation;
    const auto products = loadProducts(*workspace, generation);
    ASSERT_TRUE(products.contains("Texture/SharedTex"));
    EXPECT_EQ(products.at("Texture/SharedTex").format, "image-v1");
    EXPECT_FALSE(products.at("Texture/SharedTex").file.empty());
}



TEST(GltfAssetImportTest, FormatDecodersLoadMaterialPrefabSkinAndAnimation)
{
    registerGltfAssetImporter();
    auto workspace = makeWorkspace("Skinned.gltf", "-decoders");
    ASSERT_TRUE(importOnce(*workspace).error.empty());

    DerivedCache cache(workspace->derived);
    AssetRecord  owner = loadRecord(*workspace);
    FDerivedCurrent current;
    FDerivedManifest manifest;
    std::string error;
    ASSERT_TRUE(cache.loadCurrent(owner.uuid, current, error)) << error;
    ASSERT_TRUE(cache.loadManifest(owner.uuid, current, manifest, error)) << error;

    const auto payload = [&](const char* label) {
        for (const auto& [uuid, product] : manifest.products) {
            if (product.label == label) {
                std::filesystem::path path;
                bool source = false;
                EXPECT_TRUE(cache.productPath(owner.uuid, current, product, path, source, error)) << error;
                return path;
            }
        }
        return std::filesystem::path{};
    };
    const auto decode = [&](const char* type, const char* format, const std::filesystem::path& path) {
        AssetRecord record;
        record.type           = type;
        record.packagedFormat = format;
        std::string decodeError;
        AssetSlotHandle slot = AssetDecoderRegistry::get().decode(record, path.string(), true, decodeError);
        EXPECT_TRUE(slot) << type << ": " << decodeError;
        return slot;
    };

    const AssetSlotHandle material = decode("material", "material-v1", payload("Material/Skin"));
    ASSERT_TRUE(material);
    EXPECT_EQ(material->state, EAssetSlotState::Ready);
    const auto materialDocument =
        std::static_pointer_cast<const AssetSlot<FMaterialDocument>>(material)->resource;
    ASSERT_NE(materialDocument, nullptr);
    ASSERT_EQ(materialDocument->material.family, "pbr");
    const auto* pbr = materialDocument->material.paramsAs<FPBRFamilyParams>();
    ASSERT_NE(pbr, nullptr);
    EXPECT_FALSE(pbr->metallicSlot.hasPath());
    EXPECT_FALSE(pbr->roughnessSlot.hasPath());

    const AssetSlotHandle prefab = decode("Prefab", "prefab-v1", payload("Prefab"));
    ASSERT_TRUE(prefab);
    EXPECT_EQ(prefab->state, EAssetSlotState::Ready);
    const auto prefabDocument = std::static_pointer_cast<const AssetSlot<FPrefabDocument>>(prefab)->resource;
    ASSERT_NE(prefabDocument, nullptr);
    ASSERT_FALSE(prefabDocument->nodes.empty());
    bool hasSkinned = false;
    bool hasAnimator = false;
    for (const FPrefabNode& node : prefabDocument->nodes) {
        hasSkinned = hasSkinned || node.components.contains("SkinnedMeshRendererComponent");
        hasAnimator = hasAnimator || node.components.contains("AnimatorComponent");
    }
    EXPECT_TRUE(hasSkinned);
    EXPECT_TRUE(hasAnimator);

    const AssetSlotHandle skin = decode("Skin", "glb-v1", payload("Mesh/BodyMesh"));
    ASSERT_TRUE(skin);
    EXPECT_EQ(skin->state, EAssetSlotState::Ready);
    ASSERT_NE(std::static_pointer_cast<const AssetSlot<Skeleton>>(skin)->resource, nullptr);

    const AssetSlotHandle animation = decode("Animation", "glb-v1", payload("Mesh/BodyMesh"));
    ASSERT_TRUE(animation);
    EXPECT_EQ(animation->state, EAssetSlotState::Ready);
    ASSERT_NE(std::static_pointer_cast<const AssetSlot<SkeletonAnimationClip>>(animation)->resource, nullptr);
}

TEST(GltfAssetImportTest, RelinkAndExtractUpdateSidecar)
{
    registerGltfAssetImporter();
    auto workspace = makeWorkspace("Static.gltf", "-ops");
    ASSERT_TRUE(importOnce(*workspace).error.empty());
    const AssetMeta before = AssetMeta::loadFromFile(workspace->sidecar.string());

    AssetOperations::FOptions options;
    options.contentRoot = workspace->root.string();
    options.projectRoot = workspace->root.string();
    options.derivedRoot = workspace->derived.string();
    AssetOperations operations(options);

    std::ifstream input(workspace->source);
    nlohmann::json document;
    input >> document;
    document["meshes"][0]["name"] = "BodyRenamed";
    std::ofstream(workspace->source) << document.dump(2) << '\n';
    ASSERT_TRUE(importOnce(*workspace).error.empty());

    const FAssetWriteReport relinked =
        operations.relink(workspace->source.string(), "Mesh/BodyMesh", "Mesh/BodyRestored");
    EXPECT_TRUE(relinked.findings.empty());
    EXPECT_TRUE(relinked.bApplied);
    const AssetMeta afterRelink = AssetMeta::loadFromFile(workspace->sidecar.string());
    EXPECT_EQ(afterRelink.subassets.at("Mesh/BodyRestored"), before.subassets.at("Mesh/BodyMesh"));

    const FAssetWriteReport extracted = operations.extract(
        workspace->source.string(), "Material/Skin", "ProjectContent://Extracted/Skin.ya.material.json");
    EXPECT_TRUE(extracted.findings.empty());
    EXPECT_TRUE(extracted.bApplied);
    EXPECT_TRUE(fs::exists(workspace->root / "Extracted" / "Skin.ya.material.json"));
    const AssetMeta afterExtract = AssetMeta::loadFromFile(workspace->sidecar.string());
    ASSERT_TRUE(afterExtract.remap.contains("Material/Skin"));
    EXPECT_FALSE(afterExtract.remap.at("Material/Skin").uuid.isNil());
}

// Packing contract 6.5: a material the prefab never references is still its own
// product, but it must not enter the AssetIndex closure of the prefab. Otherwise
// every imported model would ship unused materials.
TEST(GltfAssetImportTest, UnreferencedMaterialStaysOutOfPrefabClosure)
{
    registerGltfAssetImporter();
    auto workspace = makeWorkspace("Static.gltf", "-closure");
    {
        std::ifstream input(workspace->source);
        nlohmann::json document;
        input >> document;
        document["materials"].push_back({{"name", "Extra"}});
        std::ofstream(workspace->source) << document.dump(2) << '\n';
    }
    ASSERT_TRUE(importOnce(*workspace).error.empty());

    const AssetMeta meta = AssetMeta::loadFromFile(workspace->sidecar.string());
    ASSERT_TRUE(meta.subassets.contains("Prefab"));
    ASSERT_TRUE(meta.subassets.contains("Material/Skin"));
    ASSERT_TRUE(meta.subassets.contains("Material/Extra"));

    // The Derived cache lives outside the content root so it is not itself
    // scanned as a set of native documents.
    const fs::path derivedOutside =
        workspace->root.parent_path() / (workspace->root.filename().string() + "-derived");
    std::error_code ec;
    fs::remove_all(derivedOutside, ec);
    fs::rename(workspace->derived, derivedOutside);

    VirtualFileSystem vfs;
    ya::mountProjectMounts(vfs, workspace->root.string(), workspace->root.string(), {});

    AssetRegistry registry;
    registry.setMountTable(&vfs);
    ASSERT_TRUE(registry.scanRoots({workspace->root.string()}));

    AssetIndex index;
    DerivedCache derivedCache(derivedOutside);
    ya::scanRegisteredAssetDependencies(registry, index, {}, &derivedCache);

    const std::vector<AssetNodeKey> closure =
        index.closureOf({AssetNodeKey::ofAsset(meta.subassets.at("Prefab"))});
    const auto inClosure = [&](const AssetId& id) {
        return std::find(closure.begin(), closure.end(), AssetNodeKey::ofAsset(id)) != closure.end();
    };
    EXPECT_TRUE(inClosure(meta.subassets.at("Material/Skin")));
    EXPECT_FALSE(inClosure(meta.subassets.at("Material/Extra")));

    fs::remove_all(derivedOutside, ec);
}

} // namespace
} // namespace ya
