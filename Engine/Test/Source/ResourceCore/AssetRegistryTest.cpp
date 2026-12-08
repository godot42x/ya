#include "Resource/Core/Mesh/BuiltinMeshAssets.h"
#include "Resource/Core/Meta/AssetRegistry.h"
#include "Resource/Core/Meta/AssetMeta.h"
#include "Resource/AssetManager.h"
#include "Core/Common/AssetRef.h"
#include "Core/System/VirtualFileSystem.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <optional>
#include <string>

using ya::AssetId;
using ya::AssetMeta;
using ya::AssetRegistry;
using ya::EAssetDiagnosticCode;
using ya::kEngineMountName;
using ya::kProjectContentMountName;
using ya::kProjectMountName;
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
    std::ofstream out(extendedPath(path), std::ios::binary);
#else
    std::ofstream out(path, std::ios::binary);
#endif
    out << text;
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


TEST(AssetRegistryTest, RegistersSubassetsWithOwnerLabelTypeAndPathSuffix)
{
    const fs::path root = makeTempRoot();
    const fs::path source = root / "Content" / "Fox.glb";
    writeText(source, "glTF");
    AssetMeta meta = makeMeta("Model");
    const AssetId mesh = AssetId::generate();
    const AssetId skin = AssetId::generate();
    meta.subassets["Mesh/Body"] = mesh;
    meta.subassets["Skin/Rig"]  = skin;
    const AssetId material = AssetId::generate();
    const AssetId texture  = AssetId::generate();
    const AssetId animation = AssetId::generate();
    const AssetId prefab   = AssetId::generate();
    meta.subassets["Material/Body"] = material;
    meta.subassets["Texture/Body"]  = texture;
    meta.subassets["Animation/Wave"] = animation;
    meta.subassets["Prefab"]         = prefab;
    meta.saveToFile(AssetMeta::metaPathFor(source.string()));

    AssetRegistry registry;
    ASSERT_TRUE(registry.scanRoots({root.string()}));
    ASSERT_EQ(registry.diagnosticCount(), 0u);

    const auto* parent = registry.findByUuid(meta.uuid);
    ASSERT_NE(parent, nullptr);
    const auto* meshRecord = registry.findByUuid(mesh);
    ASSERT_NE(meshRecord, nullptr);
    EXPECT_EQ(meshRecord->ownerUuid, meta.uuid);
    EXPECT_EQ(meshRecord->subassetLabel, "Mesh/Body");
    EXPECT_EQ(meshRecord->type, "Mesh");
    const auto* skinRecord = registry.findByUuid(skin);
    ASSERT_NE(skinRecord, nullptr);
    EXPECT_EQ(skinRecord->type, "Skin");
    EXPECT_EQ(skinRecord->sourcePath, normalizeAssetPathKey(source.string()) + "#Skin/Rig");
    EXPECT_EQ(registry.findByUuid(material)->type, "material");
    EXPECT_EQ(registry.findByUuid(texture)->type, "Texture");
    EXPECT_EQ(registry.findByUuid(animation)->type, "Animation");
    EXPECT_EQ(registry.findByUuid(prefab)->type, "prefab");

    const auto path = registry.pathForUuid(mesh);
    ASSERT_TRUE(path.has_value());
    EXPECT_EQ(path->substr(path->find('#')), "#Mesh/Body");
    EXPECT_EQ(registry.recordCount(), 7u);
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

TEST(AssetRegistryTest, EnsureSidecarCreatesUuidAndPersists)
{
    const fs::path root = makeTempRoot();
    const fs::path source = root / "Content" / "hero.png";
    writeText(source, "png");

    AssetRegistry registry;
    std::string error;
    ASSERT_TRUE(registry.ensureSidecarFor(source.string(), error)) << error;
    EXPECT_TRUE(error.empty());
    EXPECT_TRUE(fs::exists(AssetMeta::metaPathFor(source.string())));

    const auto* record = registry.findByPath(source.string());
    ASSERT_NE(record, nullptr);
    EXPECT_EQ(record->type, "texture");
    const std::optional<AssetId> uuid = registry.uuidForPath(source.string());
    ASSERT_TRUE(uuid.has_value());

    AssetRegistry rescan;
    ASSERT_TRUE(rescan.scanRoots({root.string()}));
    EXPECT_EQ(rescan.uuidForPath(source.string()), uuid);

    fs::remove_all(root);
}

TEST(AssetRegistryTest, EnsureSidecarIsIdempotent)
{
    const fs::path root = makeTempRoot();
    const fs::path source = root / "Content" / "wall.png";
    writeText(source, "png");

    AssetRegistry registry;
    std::string error;
    ASSERT_TRUE(registry.ensureSidecarFor(source.string(), error)) << error;
    const std::optional<AssetId> first = registry.uuidForPath(source.string());
    ASSERT_TRUE(first.has_value());

    ASSERT_TRUE(registry.ensureSidecarFor(source.string(), error)) << error;
    EXPECT_EQ(registry.uuidForPath(source.string()), first);
    EXPECT_EQ(registry.recordCount(), 1u);

    fs::remove_all(root);
}

TEST(AssetRegistryTest, EnsureSidecarRejectsUnknownExtension)
{
    const fs::path root = makeTempRoot();
    const fs::path source = root / "Content" / "blob.unknownext";
    writeText(source, "?");

    AssetRegistry registry;
    std::string error;
    EXPECT_FALSE(registry.ensureSidecarFor(source.string(), error));
    EXPECT_FALSE(error.empty());
    EXPECT_FALSE(fs::exists(AssetMeta::metaPathFor(source.string())));

    fs::remove_all(root);
}

TEST(AssetRegistryTest, ScansNativeDocumentsByTheirHead)
{
    const fs::path root = makeTempRoot();
    const AssetId  uuid = AssetId::generate();
    const fs::path document = root / "Content" / "hero.yaanim.json";
    writeText(document, "{\"type\":\"SpriteAnimationSet\",\"version\":1,\"uuid\":\"" + uuid.toString() +
                            "\",\"clips\":[]}");

    AssetRegistry registry;
    ASSERT_TRUE(registry.scanRoots({root.string()}));

    EXPECT_EQ(registry.recordCount(), 1u);
    EXPECT_EQ(registry.diagnosticCount(), 0u);

    const auto* record = registry.findByUuid(uuid);
    ASSERT_NE(record, nullptr);
    EXPECT_EQ(record->type, "SpriteAnimationSet");
    EXPECT_FALSE(record->hasSidecar);
    EXPECT_TRUE(record->hasSource);
    EXPECT_EQ(registry.uuidForPath(document.string()), std::optional<AssetId>(uuid));

    fs::remove_all(root);
}

TEST(AssetRegistryTest, NativeDocumentWithoutUuidIsADiagnostic)
{
    const fs::path root = makeTempRoot();
    const fs::path document = root / "Content" / "broken.yatileset.json";
    writeText(document, "{\"type\":\"Tileset\",\"version\":1}");

    AssetRegistry registry;
    ASSERT_TRUE(registry.scanRoots({root.string()}));

    EXPECT_EQ(registry.recordCount(), 0u);
    EXPECT_TRUE(hasCode(registry, EAssetDiagnosticCode::InvalidNativeDocument));

    fs::remove_all(root);
}


namespace
{
struct ExternalProject
{
    fs::path root;
    fs::path content;
    fs::path engine;
};

ExternalProject makeExternalProject()
{
    ExternalProject project;
    project.root = fs::temp_directory_path() / ("ya-external-meta-" + AssetId::generate().toString());
    project.content = project.root / "Content";
    project.engine  = project.root / "Engine";
    fs::create_directories(project.content);
    fs::create_directories(project.engine / "Content" / "Textures");
    fs::create_directories(project.engine / "ThirdParty" / "Models");
    return project;
}

void mountProject(VirtualFileSystem& vfs, const ExternalProject& project)
{
    vfs.mount(kProjectMountName, project.root, 1);
    vfs.mount(kProjectContentMountName, project.content, 0);
    vfs.mount(kEngineMountName, project.engine, 2, true);
}
} // namespace

TEST(AssetRegistryTest, ExternalIdentitySidecarWritesOnlyProjectMetaAndResolvesByUuidAndPath)
{
    const ExternalProject project = makeExternalProject();
    const fs::path source = project.engine / "ThirdParty" / "Models" / "cube.png";
    writeText(source, "png");

    VirtualFileSystem vfs;
    mountProject(vfs, project);
    AssetRegistry registry;
    registry.setMountTable(&vfs);
    ASSERT_TRUE(registry.scanProject(vfs));
    EXPECT_EQ(registry.recordCount(), static_cast<std::size_t>(ya::kBuiltinMeshAssets.size()));

    std::string error;
    ASSERT_TRUE(registry.ensureSidecarFor(source.string(), error)) << error;
    const fs::path externalMeta = project.root / ".ya-meta" / "Engine" / "ThirdParty" / "Models" /
                                  "cube.png.ya-meta.json";
    ASSERT_TRUE(fs::exists(externalMeta)) << externalMeta;
    EXPECT_FALSE(fs::exists(AssetMeta::metaPathFor(source.string())));

    const auto* record = registry.findByPath(source.string());
    ASSERT_NE(record, nullptr);
    EXPECT_TRUE(record->bExternalMeta);
    EXPECT_EQ(normalizeAssetPathKey(record->sidecarPath), normalizeAssetPathKey(externalMeta.string()));
    EXPECT_TRUE(record->hasSource);
    EXPECT_EQ(record->type, "texture");
    const AssetId uuid = record->uuid;

    AssetRegistry rescan;
    rescan.setMountTable(&vfs);
    ASSERT_TRUE(rescan.scanProject(vfs));
    EXPECT_EQ(rescan.uuidForPath(source.string()), std::optional<AssetId>(uuid));
    EXPECT_EQ(rescan.pathForUuid(uuid), std::optional<std::string>(normalizeAssetPathKey(source.string())));

    fs::remove_all(project.root);
}

TEST(AssetRegistryTest, ExternalOverrideMergesSettingsWithoutTouchingUpstream)
{
    const ExternalProject project = makeExternalProject();
    const fs::path source = project.engine / "Content" / "Textures" / "shared.png";
    writeText(source, "png");

    AssetMeta upstream;
    upstream.type = "texture";
    upstream.uuid = AssetId::generate();
    upstream.settings["srgb"] = true;
    upstream.settings["mipmaps"] = true;
    upstream.saveToFile(AssetMeta::metaPathFor(source.string()));

    AssetMeta overrideMeta;
    overrideMeta.type = "texture";
    overrideMeta.uuid = upstream.uuid;
    overrideMeta.bOverride = true;
    overrideMeta.basedOn = AssetMeta::stableHash(upstream);
    overrideMeta.overrides["mipmaps"] = false;
    const fs::path externalMeta = project.root / ".ya-meta" / "Engine" / "Content" / "Textures" /
                                  "shared.png.ya-meta.json";
    overrideMeta.saveToFile(externalMeta.string());

    VirtualFileSystem vfs;
    mountProject(vfs, project);
    AssetRegistry registry;
    registry.setMountTable(&vfs);
    ASSERT_TRUE(registry.scanProject(vfs));

    EXPECT_EQ(registry.recordCount(), 1u + static_cast<std::size_t>(ya::kBuiltinMeshAssets.size()));
    EXPECT_FALSE(hasCode(registry, EAssetDiagnosticCode::DuplicateUuid));
    EXPECT_FALSE(hasCode(registry, EAssetDiagnosticCode::UpstreamChanged));
    const auto* record = registry.findByUuid(upstream.uuid);
    ASSERT_NE(record, nullptr);
    EXPECT_TRUE(record->bExternalMeta);
    EXPECT_TRUE(record->meta.settings.value("srgb", false));
    EXPECT_FALSE(record->meta.settings.value("mipmaps", true));

    const AssetMeta upstreamAfter = AssetMeta::loadFromFile(AssetMeta::metaPathFor(source.string()));
    EXPECT_TRUE(upstreamAfter.settings.value("mipmaps", false));
    EXPECT_EQ(upstreamAfter.uuid, upstream.uuid);

    fs::remove_all(project.root);
}

TEST(AssetRegistryTest, ExternalOverrideReportsUpstreamChangedButStillResolves)
{
    const ExternalProject project = makeExternalProject();
    const fs::path source = project.engine / "Content" / "Textures" / "changed.png";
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
    overrideMeta.overrides["srgb"] = false;
    const fs::path externalMeta = project.root / ".ya-meta" / "Engine" / "Content" / "Textures" /
                                  "changed.png.ya-meta.json";
    overrideMeta.saveToFile(externalMeta.string());

    upstream.settings["mipmaps"] = true;
    upstream.saveToFile(AssetMeta::metaPathFor(source.string()));

    VirtualFileSystem vfs;
    mountProject(vfs, project);
    AssetRegistry registry;
    registry.setMountTable(&vfs);
    ASSERT_TRUE(registry.scanProject(vfs));

    EXPECT_TRUE(hasCode(registry, EAssetDiagnosticCode::UpstreamChanged));
    const auto* record = registry.findByUuid(upstream.uuid);
    ASSERT_NE(record, nullptr);
    EXPECT_FALSE(record->meta.settings.value("srgb", true));

    fs::remove_all(project.root);
}

TEST(AssetRegistryTest, ExternalOverrideRejectsConflictingUuid)
{
    const ExternalProject project = makeExternalProject();
    const fs::path source = project.engine / "Content" / "Textures" / "conflict.png";
    writeText(source, "png");

    AssetMeta upstream;
    upstream.type = "texture";
    upstream.uuid = AssetId::generate();
    upstream.saveToFile(AssetMeta::metaPathFor(source.string()));

    AssetMeta overrideMeta;
    overrideMeta.type = "texture";
    overrideMeta.uuid = AssetId::generate();
    overrideMeta.bOverride = true;
    overrideMeta.basedOn = AssetMeta::stableHash(upstream);
    const fs::path externalMeta = project.root / ".ya-meta" / "Engine" / "Content" / "Textures" /
                                  "conflict.png.ya-meta.json";
    overrideMeta.saveToFile(externalMeta.string());

    VirtualFileSystem vfs;
    mountProject(vfs, project);
    AssetRegistry registry;
    registry.setMountTable(&vfs);
    ASSERT_TRUE(registry.scanProject(vfs));

    EXPECT_TRUE(hasCode(registry, EAssetDiagnosticCode::ConflictingExternalUuid));
    EXPECT_EQ(registry.recordCount(), 1u + static_cast<std::size_t>(ya::kBuiltinMeshAssets.size()));
    EXPECT_NE(registry.findByUuid(upstream.uuid), nullptr);

    fs::remove_all(project.root);
}

TEST(AssetRegistryTest, ExternalSidecarWithoutSourceIsAnError)
{
    const ExternalProject project = makeExternalProject();
    const AssetMeta      meta = makeMeta("texture");
    const fs::path       externalMeta = project.root / ".ya-meta" / "Engine" / "ThirdParty" / "Models" /
                                  "missing.png.ya-meta.json";
    meta.saveToFile(externalMeta.string());

    VirtualFileSystem vfs;
    mountProject(vfs, project);
    AssetRegistry registry;
    registry.setMountTable(&vfs);
    ASSERT_TRUE(registry.scanProject(vfs));

    const auto* record = registry.findByUuid(meta.uuid);
    ASSERT_NE(record, nullptr);
    EXPECT_FALSE(record->hasSource);
    EXPECT_TRUE(hasCode(registry, EAssetDiagnosticCode::SidecarWithoutSource));

    fs::remove_all(project.root);
}

TEST(AssetRegistryTest, InvalidWindowsPathSegmentsAreErrorsAndCannotGetASidecar)
{
    const fs::path root = makeTempRoot();
    const fs::path badSource = root / "Content" / "bad.";
    writeUncreatableName(badSource, "x");

    AssetRegistry registry;
    ASSERT_TRUE(registry.scanRoots({root.string()}));
    EXPECT_TRUE(hasCode(registry, EAssetDiagnosticCode::InvalidAssetPath));
    EXPECT_EQ(registry.recordCount(), 0u);

    std::string error;
    EXPECT_FALSE(registry.ensureSidecarFor(badSource.string(), error));
    EXPECT_NE(error.find("Windows-invalid"), std::string::npos) << error;

    removeUncreatableName(badSource);
    fs::remove_all(root);
}

TEST(AssetRegistryTest, RuntimeResolverUsesSharedProjectScanForExternalMeta)
{
    // The resolver lives in the runtime module; naming its entry point is what loads it.
    (void)ya::AssetManager::get();
    const ExternalProject project = makeExternalProject();
    const fs::path source = project.engine / "ThirdParty" / "Models" / "resolver.png";
    writeText(source, "png");

    AssetMeta meta;
    meta.type = "texture";
    meta.uuid = AssetId::generate();
    meta.saveToFile((project.root / ".ya-meta" / "Engine" / "ThirdParty" / "Models" /
                     "resolver.png.ya-meta.json").string());

    VirtualFileSystem::init();
    VirtualFileSystem* vfs = VirtualFileSystem::get();
    ASSERT_NE(vfs, nullptr);
    mountProject(*vfs, project);

    const ya::IAssetRefResolver* resolver = ya::getAssetRefResolver();
    ASSERT_NE(resolver, nullptr);
    const std::optional<AssetId> uuid = resolver->uuidForPath("Engine://ThirdParty/Models/resolver.png");
    ASSERT_TRUE(uuid.has_value());
    EXPECT_EQ(*uuid, meta.uuid);
    const std::optional<std::string> path = resolver->pathForUuid(meta.uuid);
    ASSERT_TRUE(path.has_value());
    EXPECT_NE(path->find("resolver.png"), std::string::npos);

    vfs->unmount(ya::kProjectMountName);
    vfs->unmount(ya::kProjectContentMountName);
    vfs->unmount(ya::kEngineMountName);
    fs::remove_all(project.root);
}
