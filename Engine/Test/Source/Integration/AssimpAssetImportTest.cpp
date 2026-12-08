#include "Resource/Core/Meta/AssetImport.h"

#include "Resource/Core/Material/MaterialDocument.h"
#include "Resource/Core/Material/MaterialFamilies.h"
#include "Resource/Core/Meta/AssetDecoder.h"
#include "Resource/Core/Meta/AssetMeta.h"
#include "Resource/Core/Meta/DerivedCache.h"
#include "Resource/Core/Skeleton.h"
#include "Resource/Core/SkeletonAnimationSampler.h"
#include "Resource/Core/Tooling/AssetOperations.h"
#include "Resource/Import/AssimpAssetImporter.h"
#include "Resource/Loader/Model/TinyGLTFSupport.h"

#include <glm/glm.hpp>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <string>
#include <vector>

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

constexpr const char* kModelUuid = "aaaaaaaa-bbbb-4ccc-8ddd-eeeeeeeeeeee";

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

std::unique_ptr<FWorkspace> makeWorkspace(const std::string& tag)
{
    auto workspace = std::make_unique<FWorkspace>();
    workspace->root =
        fs::temp_directory_path() / ("ya-assimp-import-" + std::to_string(YA_TEST_GETPID()) + "-" + tag);
    std::error_code ec;
    fs::remove_all(workspace->root, ec);
    fs::create_directories(workspace->root);
    workspace->derived = workspace->root / "Derived";
    return workspace;
}

void writeText(const fs::path& path, const std::string& text)
{
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    out << text;
}

void writeSidecar(const fs::path& sourcePath, const std::string& type, const std::string& uuid,
                  const nlohmann::json& settings = nlohmann::json::object())
{
    AssetMeta meta;
    meta.type = type;
    std::string error;
    AssetId     id;
    EXPECT_TRUE(AssetId::parse(uuid, id, error)) << error;
    meta.uuid     = id;
    meta.settings = settings;
    meta.saveToFile(AssetMeta::metaPathFor(sourcePath.string()));
}

void copyFile(const fs::path& from, const fs::path& to)
{
    fs::create_directories(to.parent_path());
    fs::copy_file(from, to, fs::copy_options::overwrite_existing);
}

AssetRecord loadRecord(const FWorkspace& workspace)
{
    AssetRecord record;
    record.type        = "model";
    record.sourcePath  = workspace.source.string();
    record.sidecarPath = workspace.sidecar.string();
    record.hasSidecar  = true;
    record.hasSource   = true;
    record.meta        = AssetMeta::loadFromFile(workspace.sidecar.string());
    record.uuid        = record.meta.uuid;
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
    DerivedCache     cache(workspace.derived);
    AssetRecord      record = loadRecord(workspace);
    FDerivedCurrent  current;
    FDerivedManifest manifest;
    std::string      error;
    EXPECT_TRUE(cache.loadCurrent(record.uuid, current, error)) << error;
    EXPECT_TRUE(cache.loadManifest(record.uuid, current, manifest, error)) << error;
    generation = current.generation;
    std::map<std::string, FDerivedProduct> byLabel;
    for (const auto& [uuid, product] : manifest.products) {
        byLabel.emplace(product.label, product);
    }
    return byLabel;
}

fs::path productPath(const FWorkspace& workspace, const std::string& label)
{
    DerivedCache     cache(workspace.derived);
    AssetRecord      record = loadRecord(workspace);
    FDerivedCurrent  current;
    FDerivedManifest manifest;
    std::string      error;
    EXPECT_TRUE(cache.loadCurrent(record.uuid, current, error)) << error;
    EXPECT_TRUE(cache.loadManifest(record.uuid, current, manifest, error)) << error;
    for (const auto& [uuid, product] : manifest.products) {
        if (product.label != label) continue;
        fs::path path;
        bool     source = false;
        EXPECT_TRUE(cache.productPath(record.uuid, current, product, path, source, error)) << error;
        return path;
    }
    return {};
}

AssetSlotHandle decodeProduct(const char* type, const char* format, const fs::path& path)
{
    AssetRecord record;
    record.type           = type;
    record.packagedFormat = format;
    std::string     error;
    AssetSlotHandle slot = AssetDecoderRegistry::get().decode(record, path.string(), true, error);
    EXPECT_TRUE(slot) << type << ": " << error;
    return slot;
}

std::string firstLabelWithPrefix(const std::map<std::string, FDerivedProduct>& products, const std::string& prefix)
{
    for (const auto& [label, product] : products) {
        (void)product;
        if (label.rfind(prefix, 0) == 0) return label;
    }
    return {};
}

TEST(AssimpAssetImportTest, MonkeyPhongProducesPrefabMeshAndMaterial)
{
    registerAssimpAssetImporter();
    auto workspace = makeWorkspace("monkey");
    copyFile("Engine/Content/Misc/Monkey.obj", workspace->root / "Monkey.obj");
    copyFile("Engine/Content/Misc/Monkey.mtl", workspace->root / "Monkey.mtl");
    workspace->source  = workspace->root / "Monkey.obj";
    workspace->sidecar = workspace->source.string() + ".ya-meta.json";
    writeSidecar(workspace->source, "model", kModelUuid, {{"materialFamily", "phong"}, {"flipTextureV", false}});

    const FAssetImportResult result = importOnce(*workspace);
    ASSERT_TRUE(result.error.empty()) << result.error;
    EXPECT_TRUE(result.bImported);

    std::string generation;
    const auto  products = loadProducts(*workspace, generation);
    EXPECT_TRUE(products.contains("Prefab"));
    EXPECT_EQ(products.at("Prefab").format, "prefab-v1");

    const std::string meshLabel     = firstLabelWithPrefix(products, "Mesh/");
    const std::string materialLabel = firstLabelWithPrefix(products, "Material/");
    ASSERT_FALSE(meshLabel.empty());
    ASSERT_FALSE(materialLabel.empty());
    EXPECT_EQ(products.at(meshLabel).format, "glb-v1");
    EXPECT_EQ(products.at(materialLabel).format, "material-v1");

    const AssetSlotHandle material =
        decodeProduct("material", "material-v1", productPath(*workspace, materialLabel));
    ASSERT_TRUE(material);
    EXPECT_EQ(material->state, EAssetSlotState::Ready);
    const auto document = std::static_pointer_cast<const AssetSlot<FMaterialDocument>>(material)->resource;
    ASSERT_NE(document, nullptr);
    EXPECT_EQ(document->material.family, "phong");
    EXPECT_NE(document->material.paramsAs<FPhongFamilyParams>(), nullptr);
}

TEST(AssimpAssetImportTest, BackpackPbrMaterialKeepsExternalTextureSlots)
{
    registerAssimpAssetImporter();
    auto workspace = makeWorkspace("backpack");
    copyFile("Engine/Content/Assets/backpack/backpack.obj", workspace->root / "backpack.obj");
    copyFile("Engine/Content/Assets/backpack/backpack.mtl", workspace->root / "backpack.mtl");
    const char* textures[] = {"diffuse.jpg", "normal.png", "specular.jpg"};
    for (const char* texture : textures) {
        writeText(workspace->root / texture, "texture-bytes");
        writeSidecar(workspace->root / texture, "texture", AssetId::generate().toString());
    }
    workspace->source  = workspace->root / "backpack.obj";
    workspace->sidecar = workspace->source.string() + ".ya-meta.json";
    writeSidecar(workspace->source, "model", kModelUuid, {{"materialFamily", "pbr"}, {"flipTextureV", false}});

    const FAssetImportResult result = importOnce(*workspace);
    ASSERT_TRUE(result.error.empty()) << result.error;

    std::string generation;
    const auto  products = loadProducts(*workspace, generation);

    // A .obj can carry a default material next to the one its mesh uses; look for
    // the material that actually owns the MTL maps.
    bool texturedPbr = false;
    for (const auto& [label, product] : products) {
        if (label.rfind("Material/", 0) != 0) continue;
        const AssetSlotHandle material = decodeProduct("material", "material-v1", productPath(*workspace, label));
        ASSERT_TRUE(material) << label;
        const auto document = std::static_pointer_cast<const AssetSlot<FMaterialDocument>>(material)->resource;
        ASSERT_NE(document, nullptr) << label;
        if (document->material.family != "pbr") continue;
        const auto* pbr = document->material.paramsAs<FPBRFamilyParams>();
        if (pbr != nullptr && pbr->albedoSlot.textureRef.hasPath() && pbr->normalSlot.textureRef.hasPath()) {
            texturedPbr = true;
        }
    }
    EXPECT_TRUE(texturedPbr);
}

TEST(AssimpAssetImportTest, VampireSkinAndAnimationDecodeAndSample)
{
    registerAssimpAssetImporter();
    auto           workspace   = makeWorkspace("vampire");
    const fs::path vampireRoot = "Engine/ThirdParty/LearnOpenGL/resources/objects/vampire";
    copyFile(vampireRoot / "dancing_vampire.dae", workspace->root / "dancing_vampire.dae");
    const char* textures[] = {"Vampire_diffuse.png", "Vampire_emission.png", "Vampire_normal.png", "Vampire_specular.png"};
    for (const char* texture : textures) {
        writeText(workspace->root / "textures" / texture, "texture-bytes");
        writeSidecar(workspace->root / "textures" / texture, "texture", AssetId::generate().toString());
    }
    workspace->source  = workspace->root / "dancing_vampire.dae";
    workspace->sidecar = workspace->source.string() + ".ya-meta.json";
    writeSidecar(workspace->source, "model", kModelUuid, {{"materialFamily", "pbr"}, {"flipTextureV", false}});

    const FAssetImportResult result = importOnce(*workspace);
    ASSERT_TRUE(result.error.empty()) << result.error;

    std::string       generation;
    const auto        products  = loadProducts(*workspace, generation);
    const std::string skinLabel = firstLabelWithPrefix(products, "Skin/");
    const std::string animLabel = firstLabelWithPrefix(products, "Animation/");
    ASSERT_FALSE(skinLabel.empty());
    ASSERT_FALSE(animLabel.empty());
    EXPECT_EQ(products.at(skinLabel).format, "glb-v1");
    EXPECT_EQ(products.at(animLabel).format, "glb-v1");

    const AssetSlotHandle skin = decodeProduct("Skin", "glb-v1", productPath(*workspace, skinLabel));
    ASSERT_TRUE(skin);
    EXPECT_EQ(skin->state, EAssetSlotState::Ready);
    const auto skeleton = std::static_pointer_cast<const AssetSlot<Skeleton>>(skin)->resource;
    ASSERT_NE(skeleton, nullptr);
    EXPECT_FALSE(skeleton->bones.empty());

    const AssetSlotHandle animation = decodeProduct("Animation", "glb-v1", productPath(*workspace, animLabel));
    ASSERT_TRUE(animation);
    EXPECT_EQ(animation->state, EAssetSlotState::Ready);
    const auto clip =
        std::static_pointer_cast<const AssetSlot<SkeletonAnimationClip>>(animation)->resource;
    ASSERT_NE(clip, nullptr);
    EXPECT_FALSE(clip->channels.empty());

    const SkeletonPose pose = SkeletonAnimationSampler::samplePose(*skeleton, *clip, 0.0);
    EXPECT_FALSE(pose.animatedNodeIndices.empty());
}

// A sidecar whose model source is gone is an error, unless the author gitignored
// that source (generated/intermediate models). Then it is a warning: the content
// root is not broken, the file was simply never meant to be there.
TEST(AssimpAssetImportTest, GitignoredSidecarWithoutSourceIsAWarning)
{
    if (std::system("git --version >/dev/null 2>&1") != 0) {
        GTEST_SKIP() << "git is not available";
    }
    const auto countCode = [](const std::vector<FAssetFinding>& findings, const std::string& code)
    {
        std::size_t count = 0;
        for (const FAssetFinding& finding : findings) {
            if (finding.code == code) ++count;
        }
        return count;
    };

    const fs::path  root = fs::temp_directory_path() / ("ya-assimp-gitignore-" + std::to_string(YA_TEST_GETPID()));
    std::error_code ec;
    fs::remove_all(root, ec);
    fs::create_directories(root / "Content");
    const fs::path engineRoot = root / "Engine";
    fs::create_directories(engineRoot / "ThirdParty" / "Models");

    writeText(root / ".gitignore", "Engine/ThirdParty/Models/generated.obj\n");
    const std::string init = "git -C \"" + root.string() + "\" init -q >/dev/null 2>&1";
    ASSERT_EQ(std::system(init.c_str()), 0);

    AssetMeta meta;
    meta.type = "Model";
    meta.uuid = AssetId::generate();
    meta.saveToFile((root / ".ya-meta" / "Engine" / "ThirdParty" / "Models" /
                     "generated.obj.ya-meta.json")
                        .string());

    AssetOperations::FOptions options;
    options.contentRoot = (root / "Content").string();
    options.projectRoot = root.string();
    options.engineRoot  = engineRoot.string();
    AssetOperations operations(options);

    const FAssetCheckReport report = operations.check();
    EXPECT_EQ(countCode(report.findings, "SidecarWithoutSource"), 1u);
    EXPECT_EQ(report.errorCount(), 0u);
    EXPECT_GE(report.warningCount(), 1u);

    fs::remove_all(root, ec);
}

// A model that only exists under a read-only Engine mount, reached through an
// external sidecar in the project, must import without copying the source into
// the project. This is the PerfLab/Sponza shape: engine media + project sidecar.
TEST(AssimpAssetImportTest, ExternalSidecarOnReadOnlyEngineModelImportsWithoutCopy)
{
    const fs::path  root = fs::canonical(fs::temp_directory_path()) /
                           ("ya-assimp-external-" + std::to_string(YA_TEST_GETPID()));
    std::error_code ec;
    fs::remove_all(root, ec);
    fs::create_directories(root / "Content");

    const fs::path modelRelative  = "ThirdParty/LearnOpenGL/resources/objects/vampire";
    const fs::path engineModelDir = root / "Engine" / modelRelative;
    fs::create_directories(engineModelDir / "textures");

    // Symlink the real engine files under the read-only Engine mount: the source
    // bytes are never copied into the project.
    const fs::path repoEngine = fs::canonical("Engine");
    const fs::path daeTarget  = repoEngine / "ThirdParty/LearnOpenGL/resources/objects/vampire/dancing_vampire.dae";
    const fs::path daeLink    = engineModelDir / "dancing_vampire.dae";
    fs::create_symlink(daeTarget, daeLink, ec);
    ASSERT_FALSE(ec) << "cannot symlink " << daeTarget;
    const char* textures[] = {"Vampire_diffuse.png", "Vampire_emission.png", "Vampire_normal.png", "Vampire_specular.png"};
    for (const char* texture : textures) {
        fs::create_symlink(repoEngine / "ThirdParty/LearnOpenGL/resources/objects/vampire/textures" / texture,
                           engineModelDir / "textures" / texture,
                           ec);
        ASSERT_FALSE(ec) << "cannot symlink " << texture;
    }

    // External identity sidecars live in the project, keyed by mount-relative path.
    const auto writeExternal = [&](const std::string& mountRelative, const std::string& type, const AssetId& uuid)
    {
        const fs::path identity = root / ".ya-meta" / mountRelative;
        fs::create_directories(identity.parent_path());
        AssetMeta meta;
        meta.type = type;
        meta.uuid = uuid;
        meta.saveToFile(identity.string() + ".ya-meta.json");
    };
    const std::string modelKey  = "Engine/" + modelRelative.generic_string() + "/dancing_vampire.dae";
    const AssetId     modelUuid = AssetId::generate();
    writeExternal(modelKey, "model", modelUuid);
    for (const char* texture : textures) {
        writeExternal("Engine/" + modelRelative.generic_string() + "/textures/" + texture, "texture", AssetId::generate());
    }

    AssetOperations::FOptions options;
    options.contentRoot = (root / "Content").string();
    options.projectRoot = root.string();
    options.engineRoot  = (root / "Engine").string();
    options.derivedRoot = (root / "Derived").string();
    AssetOperations operations(options);

    const FAssetImportReport report = operations.importAll(true);
    EXPECT_EQ(report.failed, 0u);
    EXPECT_GE(report.imported, 1u);

    fs::remove_all(root, ec);
}

fs::path fixtureRoot()
{
    const fs::path source = fs::path(__FILE__);
    return source.parent_path().parent_path().parent_path().parent_path() / "Test/Fixtures/Models";
}

TEST(AssimpAssetImportTest, FbxHandednessFollowsAxisMetadata)
{
    registerAssimpAssetImporter();
    const fs::path fixtures = fixtureRoot();

    const auto importedVertexZ = [&](const char* fileName, const char* tag)
    {
        auto workspace = makeWorkspace(tag);
        copyFile(fixtures / fileName, workspace->root / fileName);
        workspace->source  = workspace->root / fileName;
        workspace->sidecar = workspace->source.string() + ".ya-meta.json";
        writeSidecar(workspace->source, "model", kModelUuid, {{"materialFamily", "pbr"}});
        const FAssetImportResult result = importOnce(*workspace);
        EXPECT_TRUE(result.error.empty()) << fileName << ": " << result.error;
        std::string       generation;
        const std::string meshLabel = firstLabelWithPrefix(loadProducts(*workspace, generation), "Mesh/");
        EXPECT_FALSE(meshLabel.empty()) << fileName;
        tinygltf::TinyGLTF loader;
        tinygltf::Model    model;
        std::string        warn;
        std::string        gltfError;
        EXPECT_TRUE(loader.LoadBinaryFromFile(&model, &gltfError, &warn, productPath(*workspace, meshLabel).string()));
        EXPECT_TRUE(gltfError.empty()) << gltfError;
        const tinygltf::Accessor&   accessor  = model.accessors[static_cast<size_t>(
            model.meshes.at(0).primitives.at(0).attributes.at("POSITION"))];
        const tinygltf::BufferView& view      = model.bufferViews[static_cast<size_t>(accessor.bufferView)];
        const unsigned char*        bytes     = model.buffers[0].data.data() + view.byteOffset + accessor.byteOffset;
        float                       vertex[3] = {};
        std::memcpy(vertex, bytes + sizeof(float) * 6, sizeof(vertex));
        return vertex[2];
    };
    EXPECT_NEAR(importedVertexZ("axis_right.fbx", "fbx-right"), 1.0f, 1.0e-4f);
    EXPECT_NEAR(importedVertexZ("axis_left.fbx", "fbx-left"), -1.0f, 1.0e-4f);
}

TEST(AssimpAssetImportTest, UnlitFamilyImportsItsOwnParameters)
{
    registerAssimpAssetImporter();
    auto workspace = makeWorkspace("unlit");
    copyFile("Engine/Content/Misc/Monkey.obj", workspace->root / "Monkey.obj");
    copyFile("Engine/Content/Misc/Monkey.mtl", workspace->root / "Monkey.mtl");
    workspace->source  = workspace->root / "Monkey.obj";
    workspace->sidecar = workspace->source.string() + ".ya-meta.json";
    writeSidecar(workspace->source, "model", kModelUuid, {{"materialFamily", "unlit"}});

    const FAssetImportResult result = importOnce(*workspace);
    ASSERT_TRUE(result.error.empty()) << result.error;

    std::string       generation;
    const std::string materialLabel = firstLabelWithPrefix(loadProducts(*workspace, generation), "Material/");
    ASSERT_FALSE(materialLabel.empty());
    const AssetSlotHandle material =
        decodeProduct("material", "material-v1", productPath(*workspace, materialLabel));
    ASSERT_TRUE(material);
    const auto document = std::static_pointer_cast<const AssetSlot<FMaterialDocument>>(material)->resource;
    ASSERT_NE(document, nullptr);
    EXPECT_EQ(document->material.family, "unlit");
    const FUnlitFamilyParams* params = document->material.paramsAs<FUnlitFamilyParams>();
    ASSERT_NE(params, nullptr);
    EXPECT_NE(params->baseColor0, glm::vec3(1.0f));
}

} // namespace
} // namespace ya
