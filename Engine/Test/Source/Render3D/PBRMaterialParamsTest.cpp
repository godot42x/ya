#include "Render3D/Material/PBRMaterial.h"

#include "Core/Reflection/Reflection.h"
#include "Core/TypeIndex.h"
#include "Resource/Core/Material/MaterialFamilies.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <string>
#include <vector>

namespace ya
{
namespace
{

class PBRMaterialParamsTest : public ::testing::Test
{
  protected:
    static void SetUpTestSuite() { reflection::ensureRegistryReady(); }
};

std::vector<std::string> paramNames()
{
    std::vector<std::string> names;
    for (const auto& row : material_types::kParamsOf<PBRMaterial::ParamUBO>) {
        names.emplace_back(row.name);
    }
    return names;
}

TEST_F(PBRMaterialParamsTest, ScalarTableCoversEveryWritableField)
{
    // The parameter table is the single list applyFamilyParams walks. It must
    // carry every offset-writable scalar/vector field of the shader struct, and
    // nothing else: the textures[] slot table is a runtime binding, not a knob.
    const std::vector<std::string> expected = {
        "albedo", "metallic", "roughness", "ao", "emissiveFactor", "alphaCutoff", "alphaMode"};
    EXPECT_EQ(paramNames(), expected);

    for (const auto& row : material_types::kParamsOf<PBRMaterial::ParamUBO>) {
        EXPECT_NE(row.kind, material_types::EParamKind::Other) << row.name;
        EXPECT_GT(row.size, 0u) << row.name;
    }

    const auto names = paramNames();
    EXPECT_EQ(std::find(names.begin(), names.end(), "textures"), names.end());

    // Every table row must resolve to a same-named FPBRFamilyParams field,
    // because the apply loop reads the document value by that name.
    const Class* sourceClass = ClassRegistry::instance().getClass(type_index_v<FPBRFamilyParams>);
    ASSERT_NE(sourceClass, nullptr);
    for (const std::string& name : names) {
        EXPECT_NE(sourceClass->findPropertyRecursive(name), nullptr) << name;
    }
}

TEST_F(PBRMaterialParamsTest, AlphaModeNamesMapAndUnknownRejected)
{
    PBRMaterial     material;
    FPBRFamilyParams params;

    params.alphaMode = "OPAQUE";
    ASSERT_TRUE(PBRMaterial::applyParamTable(material.getParamsMut(), params));
    EXPECT_EQ(material.getParams().alphaMode, 0);

    params.alphaMode = "MASK";
    ASSERT_TRUE(PBRMaterial::applyParamTable(material.getParamsMut(), params));
    EXPECT_EQ(material.getParams().alphaMode, 1);

    params.alphaMode = "BLEND";
    ASSERT_TRUE(PBRMaterial::applyParamTable(material.getParamsMut(), params));
    EXPECT_EQ(material.getParams().alphaMode, 2);

    // An unknown spelling must fail loudly and leave the previous value alone,
    // never silently degrade to OPAQUE.
    params.alphaMode = "MASKED";
    EXPECT_FALSE(PBRMaterial::applyParamTable(material.getParamsMut(), params));
    EXPECT_EQ(material.getParams().alphaMode, 2);
}

TEST_F(PBRMaterialParamsTest, ScalarAndVectorFieldsFlowThroughTheTable)
{
    PBRMaterial      material;
    FPBRFamilyParams params;
    params.albedo         = glm::vec3(0.25f, 0.5f, 0.75f);
    params.metallic       = 0.3f;
    params.roughness      = 0.4f;
    params.ao             = 0.9f;
    params.emissiveFactor = glm::vec3(0.1f, 0.2f, 0.3f);
    params.alphaCutoff    = 0.6f;
    params.alphaMode      = "MASK";

    ASSERT_TRUE(PBRMaterial::applyParamTable(material.getParamsMut(), params));
    const auto& written = material.getParams();
    EXPECT_FLOAT_EQ(written.albedo.x, 0.25f);
    EXPECT_FLOAT_EQ(written.albedo.y, 0.5f);
    EXPECT_FLOAT_EQ(written.albedo.z, 0.75f);
    EXPECT_FLOAT_EQ(written.metallic, 0.3f);
    EXPECT_FLOAT_EQ(written.roughness, 0.4f);
    EXPECT_FLOAT_EQ(written.ao, 0.9f);
    EXPECT_FLOAT_EQ(written.emissiveFactor.x, 0.1f);
    EXPECT_FLOAT_EQ(written.emissiveFactor.y, 0.2f);
    EXPECT_FLOAT_EQ(written.emissiveFactor.z, 0.3f);
    EXPECT_FLOAT_EQ(written.alphaCutoff, 0.6f);
    EXPECT_EQ(written.alphaMode, 1);
}

TEST_F(PBRMaterialParamsTest, GeneratedEnumTableRoundTripsNames)
{
    using namespace slang_types::DeferredRender::GBufferPass_PBR;
    EXPECT_EQ(parseAlphaMode("OPAQUE").value_or(-1), 0);
    EXPECT_EQ(parseAlphaMode("MASK").value_or(-1), 1);
    EXPECT_EQ(parseAlphaMode("BLEND").value_or(-1), 2);
    EXPECT_FALSE(parseAlphaMode("mask").has_value());
    EXPECT_FALSE(parseAlphaMode("").has_value());
}

} // namespace
} // namespace ya
