#include "Render3D/Material/PBRMaterial.h"
#include "Render3D/Material/PhongMaterial.h"
#include "Render3D/Material/UnlitMaterial.h"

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

TEST_F(PBRMaterialParamsTest, ReflectionCoversEveryWritableField)
{
    // ParamUBO's external reflection block is the single field list the apply
    // loop walks. It must carry every offset-writable scalar/vector field of the
    // shader struct, and nothing else: textures[] is a slot binding, not a knob.
    const Class* paramClass = ClassRegistry::instance().getClass(type_index_v<PBRMaterial::ParamUBO>);
    ASSERT_NE(paramClass, nullptr);

    const std::vector<std::string> expected = {
        "albedo", "metallic", "roughness", "ao", "emissiveFactor", "alphaCutoff", "alphaMode", "opacity"};
    const std::vector<std::string> names(paramClass->propertyOrder().begin(), paramClass->propertyOrder().end());
    EXPECT_EQ(names, expected);
    EXPECT_EQ(paramClass->properties().size(), expected.size());
    EXPECT_EQ(std::find(names.begin(), names.end(), "textures"), names.end());

    // Every reflected row must resolve to a same-named FPBRFamilyParams field,
    // because the apply loop reads the document value by that name.
    const Class* sourceClass = ClassRegistry::instance().getClass(type_index_v<FPBRFamilyParams>);
    ASSERT_NE(sourceClass, nullptr);
    for (const std::string& name : names) {
        EXPECT_NE(sourceClass->findPropertyRecursive(name), nullptr) << name;
    }
}

TEST_F(PBRMaterialParamsTest, AlphaModeNamesMapAndUnknownRejected)
{
    PBRMaterial      material;
    FPBRFamilyParams params;

    params.alphaMode = "OPAQUE";
    ASSERT_TRUE(PBRMaterial::applyReflectedParams(material.getParamsMut(), params));
    EXPECT_EQ(static_cast<int32_t>(material.getParams().alphaMode), 0);

    params.alphaMode = "MASK";
    ASSERT_TRUE(PBRMaterial::applyReflectedParams(material.getParamsMut(), params));
    EXPECT_EQ(static_cast<int32_t>(material.getParams().alphaMode), 1);

    params.alphaMode = "BLEND";
    ASSERT_TRUE(PBRMaterial::applyReflectedParams(material.getParamsMut(), params));
    EXPECT_EQ(static_cast<int32_t>(material.getParams().alphaMode), 2);

    // An unknown spelling must fail loudly and leave the previous value alone,
    // never silently degrade to OPAQUE.
    params.alphaMode = "MASKED";
    EXPECT_FALSE(PBRMaterial::applyReflectedParams(material.getParamsMut(), params));
    EXPECT_EQ(static_cast<int32_t>(material.getParams().alphaMode), 2);
}

TEST_F(PBRMaterialParamsTest, ScalarAndVectorFieldsFlowThroughReflection)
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
    params.opacity        = 0.35f;

    ASSERT_TRUE(PBRMaterial::applyReflectedParams(material.getParamsMut(), params));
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
    EXPECT_EQ(static_cast<int32_t>(written.alphaMode), 1);
    EXPECT_FLOAT_EQ(written.opacity, 0.35f);
}

TEST_F(PBRMaterialParamsTest, SurfaceStateIsAuthorableInEveryFamily)
{
    // The family params are the one schema: every family carries the same
    // surface fields, so an importer or a document cannot author them per
    // family and drift into a second truth.
    const char* surfaceFields[] = {"alphaMode", "alphaCutoff", "opacity", "doubleSided"};
    const Class* phongClass = ClassRegistry::instance().getClass(type_index_v<FPhongFamilyParams>);
    const Class* unlitClass = ClassRegistry::instance().getClass(type_index_v<FUnlitFamilyParams>);
    ASSERT_NE(phongClass, nullptr);
    ASSERT_NE(unlitClass, nullptr);
    for (const char* name : surfaceFields) {
        EXPECT_NE(phongClass->findPropertyRecursive(name), nullptr) << name;
        EXPECT_NE(unlitClass->findPropertyRecursive(name), nullptr) << name;
    }

    // doubleSided is authoring-only, so the renderer reads a runtime copy
    // instead of re-deriving it from a name. applyFamilyParams fills that copy
    // on a live device; the accessor itself is exercised here.
    PBRMaterial pbr;
    EXPECT_FALSE(pbr.isDoubleSided());
    pbr.setDoubleSided(true);
    EXPECT_TRUE(pbr.isDoubleSided());

    PhongMaterial phong;
    phong.setDoubleSided(true);
    EXPECT_TRUE(phong.isDoubleSided());

    UnlitMaterial unlit;
    EXPECT_FALSE(unlit.isDoubleSided());

    // The alpha mode is a render-routing decision, so it is a runtime copy too.
    EXPECT_EQ(pbr.getSurfaceAlphaMode(), ESurfaceAlphaMode::Opaque);
    pbr.setSurfaceAlphaMode(ESurfaceAlphaMode::Blend);
    EXPECT_EQ(pbr.getSurfaceAlphaMode(), ESurfaceAlphaMode::Blend);
    EXPECT_EQ(surfaceAlphaModeFromValue(1), ESurfaceAlphaMode::Mask);
    EXPECT_EQ(surfaceAlphaModeFromValue(7), ESurfaceAlphaMode::Opaque);
}

TEST_F(PBRMaterialParamsTest, EmptyTextureSlotsStayDisabled)
{
    // TextureSlot::isReady() is true for a slot with no path ("nothing to wait
    // for"), so the family texture helpers must check hasPath() before binding.
    // An empty slot that survived as enabled made the PBR shader sample the
    // white fallback as a normal map: (1,1,1) * 2 - 1 normalizes to 3^-0.5 and
    // the TBN mix turned every face normal into a diagonal, which killed SSR.
    PBRMaterial     material;
    FPBRFamilyParams params; // every slot stays pathless
    ASSERT_TRUE(material.applyFamilyParams(&params, type_index_v<FPBRFamilyParams>));

    for (const auto& slot : material.getParams().textures) {
        EXPECT_FALSE(slot.bEnable);
        EXPECT_EQ(slot.translation, glm::vec2(0.0f));
        EXPECT_EQ(slot.scale, glm::vec2(1.0f));
    }
}

TEST_F(PBRMaterialParamsTest, EnumReflectionExposesAlphaModeNames)
{
    using namespace slang_types::DeferredRender::PBRParams;

    const Enum* alphaMode = EnumRegistry::instance().getEnum(type_index_v<EAlphaMode>);
    ASSERT_NE(alphaMode, nullptr);
    EXPECT_EQ(alphaMode->getValue("OPAQUE"), 0);
    EXPECT_EQ(alphaMode->getValue("MASK"), 1);
    EXPECT_EQ(alphaMode->getValue("BLEND"), 2);
    EXPECT_TRUE(alphaMode->hasName("MASK"));
    EXPECT_FALSE(alphaMode->hasName("mask"));
}

} // namespace
} // namespace ya
