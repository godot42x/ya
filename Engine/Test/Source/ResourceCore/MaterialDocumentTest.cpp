#include "Resource/Core/Material/MaterialDocument.h"

#include "Core/Common/AssetReferenceWalk.h"
#include "Core/Common/AssetTypeRegistry.h"
#include "Core/Reflection/Reflection.h"
#include "Core/Reflection/ReflectionSerializer.h"
#include "Core/System/VirtualFileSystem.h"
#include "Resource/Core/Mesh/BuiltinMeshAssets.h"
#include "Resource/Core/Meta/AssetRegistry.h"
#include "Resource/Core/Mesh/MeshAssetRef.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using ya::AssetDocumentHeader;
using ya::AssetId;
using ya::FMaterialDocument;
using ya::FMaterialSlot;
using ya::FInPlaceMaterial;
using ya::MaterialAssetRef;
using ya::TextureRef;

namespace
{

struct TestToonParams
{
    YA_REFLECT_BEGIN(TestToonParams)
    YA_REFLECT_FIELD(_albedo)
    YA_REFLECT_FIELD(metallic)
    YA_REFLECT_FIELD(roughness)
    YA_REFLECT_END()

    TextureRef _albedo;
    float      metallic  = 0.0f;
    float      roughness = 0.5f;
};

struct TestFourthParams
{
    YA_REFLECT_BEGIN(TestFourthParams)
    YA_REFLECT_FIELD(_value)
    YA_REFLECT_END()

    float _value = 1.0f;
};

struct TestMaterialHost
{
    YA_REFLECT_BEGIN(TestMaterialHost)
    YA_REFLECT_FIELD(materials)
    YA_REFLECT_END()

    std::vector<FMaterialSlot> materials;
};

nlohmann::json refJson(const AssetId& uuid, const std::string& hint = {})
{
    nlohmann::json ref = nlohmann::json::object();
    ref["uuid"]        = uuid.toString();
    if (!hint.empty()) {
        ref["hint"] = hint;
    }
    return ref;
}

void registerTestFamilies()
{
    ya::reflection::ensureRegistryReady();
    std::string error;
    ASSERT_TRUE(ya::FMaterialFamilyRegistry::instance().registerFamily<TestToonParams>("testToon", error)) << error;
    ASSERT_TRUE(ya::FMaterialFamilyRegistry::instance().registerFamily<TestFourthParams>("testFourth", error)) << error;
}

FInPlaceMaterial makeToon()
{
    FInPlaceMaterial material;
    std::string error;
    EXPECT_TRUE(material.setFamily("testToon", error)) << error;
    return material;
}

TEST(MaterialDocumentTest, SlotFormsRoundTripAndRejectMix)
{
    FMaterialSlot empty;
    EXPECT_TRUE(empty.isEmpty());
    EXPECT_TRUE(ya::serializeMaterialSlotJson(empty).empty());

    const AssetId material = AssetId::generate();
    FMaterialSlot assetSlot;
    assetSlot.asset.setAssetId(material, "ProjectContent://Materials/Shared.ya.material.json");
    const nlohmann::json assetJson = ya::serializeMaterialSlotJson(assetSlot);
    EXPECT_EQ(assetJson["asset"]["uuid"], material.toString());
    EXPECT_EQ(assetJson["asset"]["hint"], "ProjectContent://Materials/Shared.ya.material.json");
    FMaterialSlot readAsset;
    ya::deserializeMaterialSlotJson(readAsset, assetJson);
    EXPECT_TRUE(readAsset.hasAsset());
    EXPECT_EQ(readAsset.asset.getAssetId(), material);

    registerTestFamilies();
    FMaterialSlot inlineSlot;
    std::string error;
    ASSERT_TRUE(inlineSlot.inPlace.setFamily("testToon", error)) << error;
    inlineSlot.inPlace.paramsAs<TestToonParams>()->roughness = 0.6f;
    const nlohmann::json inlineJson = ya::serializeMaterialSlotJson(inlineSlot);
    EXPECT_EQ(inlineJson["inPlace"]["family"], "testToon");
    EXPECT_EQ(inlineJson["inPlace"]["roughness"], 0.6f);
    EXPECT_FALSE(inlineJson["inPlace"].contains("values"));
    FMaterialSlot readInline;
    ya::deserializeMaterialSlotJson(readInline, inlineJson);
    EXPECT_TRUE(readInline.hasInPlace());
    EXPECT_EQ(readInline.inPlace.family, "testToon");
    EXPECT_FLOAT_EQ(readInline.inPlace.paramsAs<TestToonParams>()->roughness, 0.6f);

    // A slot has exactly one source. Carrying both must be rejected with a
    // stated reason, never resolved by preferring one of them.
    nlohmann::json mixed = inlineJson;
    mixed["asset"]       = refJson(material);
    bool bRejectedMix    = false;
    try {
        ya::deserializeMaterialSlotJson(readAsset, mixed);
    }
    catch (const std::runtime_error& mixError) {
        bRejectedMix = true;
        EXPECT_NE(std::string(mixError.what()).find("both"), std::string::npos) << mixError.what();
    }
    EXPECT_TRUE(bRejectedMix);

    nlohmann::json bad = inlineJson;
    bad["values"]       = nlohmann::json::object();
    EXPECT_THROW(ya::deserializeMaterialSlotJson(readInline, bad), std::runtime_error);
}

TEST(MaterialDocumentTest, ParamsAsRejectsMismatchedParamsType)
{
    registerTestFamilies();

    FInPlaceMaterial empty;
    EXPECT_EQ(empty.paramsAs<TestToonParams>(), nullptr);

    FInPlaceMaterial material = makeToon();
    ASSERT_NE(material.paramsAs<TestToonParams>(), nullptr);
    EXPECT_EQ(material.paramsType(), ya::type_index_v<TestToonParams>);
    EXPECT_EQ(material.paramsAs<TestFourthParams>(), nullptr);

    std::string error;
    ASSERT_TRUE(material.setFamily("testFourth", error)) << error;
    EXPECT_EQ(material.paramsAs<TestToonParams>(), nullptr);
    ASSERT_NE(material.paramsAs<TestFourthParams>(), nullptr);
    EXPECT_FLOAT_EQ(material.paramsAs<TestFourthParams>()->_value, 1.0f);
}

TEST(MaterialDocumentTest, SlotWithTwoSourcesIsInvalidForReferenceWalk)
{
    const AssetId    material = AssetId::generate();
    nlohmann::json   mixed    = {
        {"asset", refJson(material)},
        {"inPlace", {{"family", "testToon"}}},
    };
    nlohmann::json host = {
        {"materials", nlohmann::json::array({mixed})},
    };
    const ya::AssetReferenceWalkResult result =
        ya::walkReflectedAssetReferences(host, "TestMaterialHost", "components.MeshRenderer");
    ASSERT_EQ(result.issues.size(), 1u);
    EXPECT_EQ(result.issues[0].kind, ya::EAssetDeclarationIssue::MalformedDocument);
    EXPECT_NE(result.issues[0].message.find("both"), std::string::npos) << result.issues[0].message;
    EXPECT_TRUE(result.references.empty());
}

TEST(MaterialDocumentTest, CompositionInheritsBaseForUncoveredFields)
{
    registerTestFamilies();
    const AssetId parentId = AssetId::generate();
    FMaterialDocument parent;
    parent.material = makeToon();
    parent.material.paramsAs<TestToonParams>()->metallic  = 0.2f;
    parent.material.paramsAs<TestToonParams>()->roughness = 0.9f;
    parent.material.overriddenFields                     = {"metallic", "roughness"};

    FMaterialDocument child;
    child.material = makeToon();
    child.material.parent.setAssetId(parentId, {});
    child.material.paramsAs<TestToonParams>()->metallic = 0.7f;
    child.material.overriddenFields                     = {"metallic"};

    const auto resolve = [&](const AssetId& id) -> const FMaterialDocument* {
        return id == parentId ? &parent : nullptr;
    };

    ya::FComposedMaterialParams effective;
    std::string error;
    ASSERT_TRUE(ya::composeMaterialEffectiveParams(child.material, resolve, effective, error)) << error;
    const auto* params = static_cast<const TestToonParams*>(effective.get());
    ASSERT_NE(params, nullptr);
    EXPECT_FLOAT_EQ(params->metallic, 0.7f);
    EXPECT_FLOAT_EQ(params->roughness, 0.9f);

    const nlohmann::json sparse = ya::serializeInPlaceMaterialJson(child.material, resolve);
    EXPECT_FLOAT_EQ(sparse["metallic"].get<float>(), 0.7f);
    EXPECT_FALSE(sparse.contains("roughness"));
}

TEST(MaterialDocumentTest, ReusableDocumentUsesLowercaseHeadAndFlatValues)
{
    registerTestFamilies();
    const AssetId uuid = AssetId::generate();
    nlohmann::json document = {
        {"type", "material"},
        {"version", 1},
        {"uuid", uuid.toString()},
        {"family", "testToon"},
        {"roughness", 0.4},
    };

    FMaterialDocument parsed;
    std::string error;
    ASSERT_TRUE(ya::parseMaterialDocumentJson(document, parsed, error)) << error;
    EXPECT_EQ(parsed.header.type, "material");
    EXPECT_EQ(parsed.header.version, 1u);
    EXPECT_EQ(parsed.header.uuid, uuid);
    EXPECT_EQ(parsed.material.family, "testToon");
    EXPECT_FLOAT_EQ(parsed.material.paramsAs<TestToonParams>()->roughness, 0.4f);

    const nlohmann::json written = ya::serializeMaterialDocumentJson(parsed);
    EXPECT_EQ(written["type"], "material");
    EXPECT_EQ(written["version"], 1u);
    EXPECT_EQ(written["uuid"], uuid.toString());
    EXPECT_EQ(written["family"], "testToon");
    EXPECT_FLOAT_EQ(written["roughness"], 0.4f);
    EXPECT_FALSE(written.contains("values"));

    nlohmann::json bad = document;
    bad["type"]        = "Material";
    EXPECT_FALSE(ya::parseMaterialDocumentJson(bad, parsed, error));
}

TEST(MaterialDocumentTest, ReferenceWalkDelegatesSlotAndFamilyValues)
{
    registerTestFamilies();
    const AssetId material = AssetId::generate();
    const AssetId texture  = AssetId::generate();
    nlohmann::json host = {
        {"materials",
         nlohmann::json::array({
             nlohmann::json::object(),
             {{"asset", refJson(material)}},
             {{"inPlace",
               {{"family", "testToon"},
                {"parent", refJson(material)},
                {"_albedo", refJson(texture)}}}},
         })},
    };

    const ya::AssetReferenceWalkResult result =
        ya::walkReflectedAssetReferences(host, "TestMaterialHost", "components.MeshRenderer");
    for (const auto& issue : result.issues) {
        ADD_FAILURE() << issue.origin << ": " << issue.message;
    }
    ASSERT_TRUE(result.issues.empty());
    ASSERT_EQ(result.references.size(), 3u);
    EXPECT_EQ(result.references[0].uuid, material);
    EXPECT_EQ(result.references[0].expectedType, "material");
    EXPECT_EQ(result.references[0].origin, "components.MeshRenderer.materials[1].asset");
    EXPECT_EQ(result.references[1].uuid, material);
    EXPECT_EQ(result.references[1].origin, "components.MeshRenderer.materials[2].inPlace.parent");
    EXPECT_EQ(result.references[2].uuid, texture);
    EXPECT_EQ(result.references[2].expectedType, "Texture");
    EXPECT_EQ(result.references[2].origin, "components.MeshRenderer.materials[2].inPlace._albedo");
}

TEST(MaterialDocumentTest, CompositionAppliesParentThenChildAndSavesSparse)
{
    registerTestFamilies();
    const AssetId parentId = AssetId::generate();
    FMaterialDocument parent;
    parent.material    = makeToon();
    parent.material.paramsAs<TestToonParams>()->roughness = 0.25f;
    FMaterialDocument child;
    child.material = makeToon();
    child.material.parent.setAssetId(parentId, {});
    child.material.paramsAs<TestToonParams>()->metallic = 0.8f;
    child.material.overriddenFields                     = {"metallic"};

    const auto resolve = [&](const AssetId& id) -> const FMaterialDocument* {
        return id == parentId ? &parent : nullptr;
    };

    ya::FComposedMaterialParams effective;
    std::string error;
    ASSERT_TRUE(ya::composeMaterialEffectiveParams(child.material, resolve, effective, error)) << error;
    EXPECT_EQ(effective.paramsType, ya::type_index_v<TestToonParams>);
    const auto* params = static_cast<const TestToonParams*>(effective.get());
    EXPECT_FLOAT_EQ(params->metallic, 0.8f);
    EXPECT_FLOAT_EQ(params->roughness, 0.25f);
    const nlohmann::json sparse = ya::serializeInPlaceMaterialJson(child.material, resolve);
    ASSERT_TRUE(sparse.contains("metallic"));
    EXPECT_FLOAT_EQ(sparse["metallic"].get<float>(), 0.8f);
    EXPECT_FALSE(sparse.contains("roughness"));
}

TEST(MaterialDocumentTest, CompositionRejectsParentCyclesAndCrossFamily)
{
    registerTestFamilies();
    const AssetId first  = AssetId::generate();
    const AssetId second = AssetId::generate();
    FMaterialDocument a;
    a.material = makeToon();
    a.material.parent.setAssetId(second, {});
    FMaterialDocument b;
    b.material = makeToon();
    b.material.parent.setAssetId(first, {});
    const auto resolve = [&](const AssetId& id) -> const FMaterialDocument* {
        return id == first ? &a : (id == second ? &b : nullptr);
    };
    ya::FComposedMaterialParams effective;
    std::string error;
    EXPECT_FALSE(ya::composeMaterialEffectiveParams(a.material, resolve, effective, error));
    EXPECT_NE(error.find("cycle"), std::string::npos);

    FMaterialDocument other;
    other.material = makeToon();
    std::string familyError;
    ASSERT_TRUE(other.material.setFamily("testFourth", familyError)) << familyError;
    FMaterialDocument child;
    child.material = makeToon();
    child.material.parent.setAssetId(second, {});
    const auto resolveOther = [&](const AssetId& id) -> const FMaterialDocument* {
        return id == second ? &other : nullptr;
    };
    EXPECT_FALSE(ya::composeMaterialEffectiveParams(child.material, resolveOther, effective, error));
    EXPECT_NE(error.find("does not match"), std::string::npos);
}

TEST(MaterialDocumentTest, FourthReflectedFamilyComposesWithoutCodeChanges)
{
    registerTestFamilies();
    FMaterialDocument document;
    document.material = makeToon();
    std::string error;
    ASSERT_TRUE(document.material.setFamily("testFourth", error)) << error;
    document.material.paramsAs<TestFourthParams>()->_value = 3.5f;
    ya::FComposedMaterialParams effective;
    ASSERT_TRUE(ya::composeMaterialEffectiveParams(document.material, {}, effective, error)) << error;
    EXPECT_FLOAT_EQ(static_cast<const TestFourthParams*>(effective.get())->_value, 3.5f);
}

TEST(MaterialDocumentTest, SlotVectorRoundTripsThroughRuntimeReflection)
{
    registerTestFamilies();
    const AssetId shared = AssetId::generate();

    TestMaterialHost host;
    FMaterialSlot    assetSlot;
    assetSlot.asset.setAssetId(shared, "ProjectContent://Materials/Shared.ya.material.json");
    host.materials.push_back(assetSlot);

    FMaterialSlot inlineSlot;
    std::string   familyError;
    ASSERT_TRUE(inlineSlot.inPlace.setFamily("testToon", familyError)) << familyError;
    inlineSlot.inPlace.paramsAs<TestToonParams>()->metallic = 0.75f;
    host.materials.push_back(inlineSlot);

    const nlohmann::json json = ya::ReflectionSerializer::serializeByRuntimeReflection(
        &host, ya::type_index_v<TestMaterialHost>, "TestMaterialHost");
    ASSERT_TRUE(json.contains("materials"));
    ASSERT_EQ(json["materials"].size(), 2u);

    TestMaterialHost restored;
    ya::ReflectionSerializer::deserializeByRuntimeReflection(
        &restored, ya::type_index_v<TestMaterialHost>, json, "TestMaterialHost");

    ASSERT_EQ(restored.materials.size(), 2u);
    ASSERT_TRUE(restored.materials[0].asset.hasAsset());
    EXPECT_EQ(restored.materials[0].asset.getAssetId(), shared);
    ASSERT_TRUE(restored.materials[1].inPlace.hasFamily());
    EXPECT_EQ(restored.materials[1].inPlace.family, "testToon");
    ASSERT_NE(restored.materials[1].inPlace.paramsAs<TestToonParams>(), nullptr);
    EXPECT_FLOAT_EQ(restored.materials[1].inPlace.paramsAs<TestToonParams>()->metallic, 0.75f);
}

TEST(MaterialDocumentTest, SaveWritesFlatDocumentAndKeepsUuidAcrossReopen)
{
    namespace fs = std::filesystem;
    registerTestFamilies();

    const fs::path root = fs::temp_directory_path() / ("ya-material-save-" + AssetId::generate().toString());
    fs::create_directories(root / "Content");
    if (VirtualFileSystem::get() == nullptr) {
        VirtualFileSystem::init();
    }
    VirtualFileSystem* vfs = VirtualFileSystem::get();
    ASSERT_NE(vfs, nullptr);
    vfs->mount(ya::kProjectMountName, root, 1);
    vfs->mount(ya::kProjectContentMountName, root / "Content", 0);

    FMaterialDocument document;
    document.header.type = "material";
    document.header.version = 1;
    document.header.uuid = AssetId::generate();
    std::string error;
    ASSERT_TRUE(document.material.setFamily("testToon", error)) << error;
    document.material.paramsAs<TestToonParams>()->metallic = 0.25f;

    const std::string path = "ProjectContent://Materials/Saved.ya.material.json";
    ASSERT_TRUE(ya::writeMaterialDocumentFile(document, path, {}, error)) << error;

    const fs::path host = root / "Content" / "Materials" / "Saved.ya.material.json";
    ASSERT_TRUE(fs::exists(host));
    std::ifstream in(host, std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    in.close();
    const nlohmann::json written = nlohmann::json::parse(text);
    EXPECT_EQ(written["uuid"], document.header.uuid.toString());
    EXPECT_EQ(written["type"], "material");
    EXPECT_EQ(written["family"], "testToon");
    EXPECT_FLOAT_EQ(written["metallic"].get<float>(), 0.25f);

    auto reopened = ya::MaterialDocumentTraits::parse(text, error);
    ASSERT_NE(reopened, nullptr) << error;
    EXPECT_EQ(reopened->header.uuid, document.header.uuid);
    ASSERT_NE(reopened->material.paramsAs<TestToonParams>(), nullptr);
    EXPECT_FLOAT_EQ(reopened->material.paramsAs<TestToonParams>()->metallic, 0.25f);

    document.material.paramsAs<TestToonParams>()->metallic = 0.75f;
    ASSERT_TRUE(ya::writeMaterialDocumentFile(document, path, {}, error)) << error;
    std::ifstream in2(host, std::ios::binary);
    const std::string text2((std::istreambuf_iterator<char>(in2)), std::istreambuf_iterator<char>());
    in2.close();
    auto reopenedAgain = ya::MaterialDocumentTraits::parse(text2, error);
    ASSERT_NE(reopenedAgain, nullptr) << error;
    EXPECT_EQ(reopenedAgain->header.uuid, document.header.uuid);
    EXPECT_FLOAT_EQ(reopenedAgain->material.paramsAs<TestToonParams>()->metallic, 0.75f);

    vfs->unmount(ya::kProjectMountName);
    vfs->unmount(ya::kProjectContentMountName);
    fs::remove_all(root);
}

TEST(MaterialDocumentTest, BuiltinMeshHintsAndIdsAreCanonical)
{
    EXPECT_EQ(ya::builtinMeshHint(ya::EPrimitiveGeometry::Cube), "Builtin://Mesh/Cube");
    EXPECT_EQ(ya::builtinMeshHint(ya::EPrimitiveGeometry::Sphere), "Builtin://Mesh/Sphere");
    EXPECT_EQ(ya::builtinMeshHint(ya::EPrimitiveGeometry::Plane), "Builtin://Mesh/Plane");
    EXPECT_EQ(ya::builtinMeshHint(ya::EPrimitiveGeometry::Cylinder), "Builtin://Mesh/Cylinder");
    EXPECT_EQ(ya::builtinMeshHint(ya::EPrimitiveGeometry::Cone), "Builtin://Mesh/Cone");
    EXPECT_EQ(ya::builtinMeshHint(ya::EPrimitiveGeometry::Quad), "Builtin://Mesh/Quad");
    for (const ya::FBuiltinMeshAsset& asset : ya::kBuiltinMeshAssets) {
        ya::AssetId id;
        std::string error;
        ASSERT_TRUE(ya::AssetId::parse(asset.uuid, id, error)) << error;
        EXPECT_EQ(ya::builtinMeshGeometry(id), asset.geometry);
    }
}

TEST(MaterialDocumentTest, MaterialAndMeshRefsCarryDocumentTypeNames)
{
    MaterialAssetRef ref;
    const ya::AssetTypeDesc desc = ref.assetTypeDesc();
    EXPECT_EQ(desc.name, "material");
    EXPECT_EQ(desc.extensions, std::vector<std::string>{".ya.material.json"});

    ya::MeshAssetRef mesh;
    EXPECT_EQ(mesh.assetTypeDesc().name, "Mesh");
    EXPECT_TRUE(mesh.getHint().empty());
}

} // namespace
