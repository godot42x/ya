#include "Resource/Core/Tooling/AssetOperations.h"

#include "Core/Common/AssetTypeRegistry.h"

#include <gtest/gtest.h>

#include <map>
#include <string>

namespace ya
{

namespace
{

std::map<std::string, std::string> reportedPacking()
{
    AssetOperations::FOptions options;
    options.contentRoot = ".";
    AssetOperations operations(std::move(options));

    std::map<std::string, std::string> state;
    for (const FAssetTypePacking& type : operations.assetTypes().types) {
        for (const FAssetTypePackingSuffix& suffix : type.suffixes) {
            state[suffix.suffix] = suffix.packing;
        }
    }
    return state;
}

} // namespace

TEST(AssetTypePackingTest, ReportedPackingIsTheDeclarationTheTypeMade)
{
    // No second opinion between the type and the packer: whatever a type declares is what
    // the package policy reports. An earlier version let the packer upgrade a type to
    // "shippable" because some other class in the process had registered a dependency
    // producer for one of its suffixes -- a rule that cannot answer for the bytes.
    const std::map<std::string, std::string> reported = reportedPacking();

    int checked = 0;
    for (const AssetTypeDesc& type : AssetTypeRegistry::get().types()) {
        if (type.extensions.empty() || type.packing == EAssetPacking::Auto) {
            continue;
        }
        const std::string expected = type.packing == EAssetPacking::Shippable ? "shippable" : "needs_producer";
        for (const std::string& extension : type.extensions) {
            ASSERT_EQ(reported.at(extension), expected) << type.name << " " << extension;
            ++checked;
        }
    }
    EXPECT_GT(checked, 0);
}

TEST(AssetTypePackingTest, ImportInputIsRefusedWhereAuthoredDocumentsShip)
{
    // The two families a suffix list cannot tell apart on its own. An authored document
    // (scene, UI document, texture) is bytes the runtime reads, and its format's producer
    // proves the edge set. A source model is import input: the shipped bytes are the
    // cooked product, so nothing can prove the input's nested references -- refusing it
    // is not the same verdict as "the runtime cannot read it".
    const std::map<std::string, std::string> reported = reportedPacking();

    for (const char* suffix : {".scene.json", ".yaui.json", ".png"}) {
        ASSERT_EQ(reported.at(suffix), "shippable") << suffix;
    }
    for (const char* suffix : {".gltf", ".glb", ".obj", ".fbx", ".dae", ".mtl", ".bin"}) {
        ASSERT_EQ(reported.at(suffix), "needs_producer") << suffix;
    }
}

} // namespace ya
